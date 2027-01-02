# 35_async_loading — loading scenes without stalling frames

Status: mostly implemented. See the step tags in [PLAN.md](PLAN.md).

Builds on [01_core_architecture](../01_core_architecture/DESIGN.md),
[03_assets](../03_assets/DESIGN.md), [04_scene_graph](../04_scene_graph/DESIGN.md),
[05_server](../05_server/DESIGN.md), [07_rendering](../07_rendering/DESIGN.md),
[08_events](../08_events/DESIGN.md) and
[23_scripting](../23_scripting/DESIGN.md).

## 1. Purpose and scope

Load a scene and everything it needs while the engine keeps rendering, show a
loading screen with a progress bar meanwhile, and switch to the new scene when
it is ready. Several scenes may be loaded, but exactly one is active.

Out of scope:

- more than one active scene (drawing or simulating scenes together);
- sectors. A later project may add sectors *inside* a scene and preload
  their objects, so physics and the other systems stay in one scene;
- asset memory budgets and eviction, asynchronous save;
- asynchronous loading in the editor, MCP `load_scene` and
  `genie_load_scene`, which stay synchronous.

Owns `src/loading/` (new). Changes `src/server`, `src/assets`, `src/render`,
`src/imgui/genie_ui_renderer`, `src/audio`, the per-scene managers,
`src/scripting`, `src/editor` (game shell, play mode), `app/`,
`projects/demo`.

## 2. Design goals

1. No frame is held up by file I/O or decoding.
2. Render-thread work for a load is limited by a per-frame time budget.
3. A scene is never drawn or simulated while incomplete.
4. A failed or cancelled load leaves the loaded scenes untouched.
5. `load()` and single-scene projects need no change.
6. Same behaviour on `sdl3_gpu`, `sdl3_gl` and wasm.

## 3. Why loading freezes today

1. `scene_manager::load()` is synchronous. Scripts run it on the render
   thread; an RMI call runs it under the session write lock, which the render
   thread needs.
2. `asset_manager::load()` is asynchronous but mostly only validates. Image
   decode and GPU upload happen in `get_or_load_texture()` on the render
   thread, at first draw.
3. Sound init, font parsing, shader pipeline creation and script compilation
   are also first-use work on the render thread.

Reading the scene file on a worker alone would leave most of the stall.

## 4. The active scene

`scene_manager` holds the name of the one active scene.

- Only the active scene is ticked: scripts, physics, navigation, animation,
  particles, audio sources and video. Today every registered scene is ticked.
- The first scene registered becomes active. `set_active` changes it, at the
  next frame boundary.
- Other loaded scenes are dormant: held in memory, not ticked. This is how a
  loading screen waits to be used.
- `load()` over the active name keeps that name active, so existing
  `genie.scene.load(path)` calls behave as before. `load()` under a new name
  now gives a dormant scene.
- A `Viewport` whose `"scene"` is `"*"` draws the active scene; a name draws
  that scene, as today. `GameShell` uses `"*"`.

**Switching.** Leaving a scene releases its runtime state (script instances
with `on_disable`/`on_destroy`, physics world, navigation grid, animation,
particle, video and sound-source state). Its objects and fields remain.
Activating it again builds that state anew, `on_start` included. Manager
clocks are reset so dormant time is not simulated. Music and input maps belong
to the session and continue across a switch.

The same release applies when the active scene is replaced or unloaded:
`context::begin_scene_frame()` releases everything whenever the active scene
*instance* changes. The context holds the scene it ticked last until then, so
the old scene's scripts still reach their objects in `on_disable`/`on_destroy`
however it was replaced. The session tick checks again after the network
received its messages, as the host may just have moved a joined player to
another scene. Only one scene ever holds runtime state, so managers that
key it by the scene's `"name"` field cannot mix two scenes up.

## 5. Asynchronous loading

### `scene_loader`

Per-session manager on `genie::context`, registered
`"__GenieSceneLoader"`. It owns load jobs and one thread that runs them in
request order. The files of one job load in parallel on the asset manager's
pool (`asset_manager::pool()`, spec/66 AST-4), at most `loading.workers` at a
time; the job's thread waits, never a pool worker.

| State | Thread | Work |
|---|---|---|
| `queued` | - | waiting for an earlier job |
| `reading` | worker | read and deserialize, `link_objects()`, `reindex_objects()` |
| `discovering` | worker | collect the dependency set and its size |
| `loading` | workers | load assets; decode images and sounds; parse fonts |
| `finalizing` | render | budgeted GPU uploads |
| `done` / `failed` / `cancelled` | render | terminal |

The scene is private to the job until `done`, when it is registered in one
frame.

**Dependency discovery** walks a set of objects (here, the whole scene) and
returns `(class, path)` pairs, transitively: mesh to atlas and shader,
atlas to pages, shader to textures, tileset to atlas, prefab to its contents,
camera to post effects, script component to script. Plain asset fields are
found by their `AssetRef` attribute, so a component class needs no code here.
It uses the same paths as the lazy `resolved_*()` accessors so they hit the
cache. Taking a set of objects lets a later sector design reuse it.

Scripts name assets too: the modules they import, every quoted text that reads
like an asset's path, and their slots' parameters. These are guesses
(`asset_dependency::optional`): without such a file they are dropped silently,
and package checks do not follow scripts. A path built at run time cannot be
found; the caller lists those in `"preload"`.

Workers produce CPU data only, never call SDL, GL or Dear ImGui and never
take the session lock.

### Per-frame flow

`scene_loader::pump(renderer)` runs at the top of `update_session()` in every
simulation state. It advances the job, sends and dispatches events, performs
the scene switches, and keeps the session dirty while a job is active. In
`finalizing` it takes work until the budget is spent, always at least one
item; large textures upload in row bands.

Uploading does not wait for the workers to finish: the same budgeted step runs
while they decode, and decoded images waiting for it are limited to 64 MB
(spec/66 AST-1): above that no further image is started. A texture asset checks its file's
header only, so each image is decoded once.

Asset cache entries are created in `asset_manager` when a job starts them, in
`loading` state, so other requests for the same path share one instance. The
cache is synchronized; only GPU upload and scene registration need the render
thread.

### Loading screen (optional)

Without a `loading_scene` the current scene stays active and playable while
the new one loads in the background. The new scene is registered dormant, and
the game calls `set_active` when it wants it, typically on the finish event.

A loading screen is an ordinary scene, so it can use anything a scene can.
The game loads it once with `load()` (it must be small) and it stays dormant.
`load_async` names it:

1. The loading scene becomes active. The previous scene is released
   (section 4) but stays loaded.
2. The job runs; the loading scene's scripts receive progress events.
3. On success the new scene is registered and, if `activate` is true (the
   default with a loading screen), becomes active.
4. On failure or cancel the previous scene is activated again.

With `activate` false the loading screen stays up until something calls
`set_active`, e.g. "press any key".

`activate` defaults to true with a loading screen and false without one. A
load over the active scene's own name replaces it when done, so it always
activates; `activate=False` is rejected there.

`genie.scene.load()` over the active scene uses the project's `loading.scene`
the same way, loading it on first use. Not in a network session: the joined
peers follow the host's active scene and would be sent to the loading screen.

### The start of a scene

`context::begin_scene_frame()` lets a scene run for the first time only once
what it needs is loaded (`scene_start`, `src/loading/scene_start.hpp`). This
is the one place every scene passes, whoever loaded it: `load()`, an RMI
client, a network host, a saved game, the editor's Play. What an async load
brought is in the caches, so such a scene starts at once.

- It collects the dependencies as above, requests them through
  `asset_manager::load()` and the images through the `texture_streamer`, and
  asks again every frame. Loaded or failed, a dependency is settled.
- Meanwhile nothing is simulated (`context::scene_waiting`). The replaced
  scene keeps its runtime state and is what the game view draws
  (`context::shown_scene()`), without UI input; at startup there is none and
  the view is empty. In a network session the peers are still pinged and what
  arrives is kept for the first frame.
- A scene that started is never held again, whatever is spawned in it. Stop
  forgets it, so the next Play waits anew. The editor's edit mode never waits.
- `app_client` prints the ready marker, and `--exit_after_frames` counts, from
  the start of the scene (`scene_manager.started`).

Spawned later, a sprite shows up when its image and its own shader are loaded;
it is never drawn with the built-in shader meanwhile.

### The previous scene

The previous scene is not unloaded automatically. `scene_manager` records the
last active scene that was not a loading screen, so the new scene can free it:
it is the `previous` parameter of `scene_load_finished` (the scene to be left,
also when the switch is still pending) and `genie.scene.previous` in scripts,
valid from the new scene's `on_start`. It is empty when there is none or when
the old scene was replaced under the same name.

At startup in game mode, if the project sets `"loading.scene"`, `app_client`
loads it synchronously and loads the first scene with `load_async` using it.
The ready marker is printed once the first scene runs.

## 6. Public API contract

### `scene_manager` additions

| Method | Parameters | Notes |
|---|---|---|
| `set_active` | `name` | throws if not loaded |
| `active` | | returns the active name, or none |
| `previous` | | returns the previous scene name, or none |
| `started` | | whether the active scene runs, not waiting for its assets |

Unloading the active scene leaves no active scene.

### `scene_loader` methods

| Method | Parameters | Result and failure |
|---|---|---|
| `load_async` | `path`, `name`; optional `loading_scene`, `activate` (default: true with `loading_scene` or over the active name, else false), `preload` | `request` (int). Throws on an empty or escaping path, or a `loading_scene` that is not loaded or equals `name`. Cancels an unfinished job of the same `name`. A loaded scene of that name is replaced only on success. |
| `cancel` | `request` | no-op if terminal |
| `status` | `request` | `state`, `progress`, `error`, `name`, `path`; throws on an unknown request |

`status` exists because event subscription is C++ only.
`scene_manager::unload(name)` and a synchronous `load` of `name` cancel its
jobs.

### Events

`source_id` is the scene name key; delivered on the render thread.

| Channel | Extra params |
|---|---|
| `scene_load_started` | |
| `scene_load_progress` | `progress`, `stage`, `items_done`, `items_total` |
| `scene_load_finished` | `failed_assets`, `previous` |
| `scene_load_failed` | `error` |
| `scene_load_cancelled` | |

All carry `request`, `name`, `path`. `progress` is 0..1, never decreases, and
is sent at most once a frame: reading 0.05, loading 0.75 by file bytes,
finalizing 0.20. A broken asset is listed in `failed_assets` and does not
fail the load.

### Scripts

New: `genie.scene.load_async(path, name=None, loading_scene=None,
activate=None, preload=())`, `genie.scene.set_active(name)`,
`genie.scene.unload(name)` and the `genie.scene.previous` property. `name` defaults to the current scene.
`Behaviour` gets `on_load_started`, `on_load_progress` and `on_load_finished`
(also on failure or cancel, with `error` set), delivered to the scripts of
the active scene. No handle is returned to scripts, because the caller is
destroyed when the loading screen takes over; the request lives on in the
engine. `genie.scene.load()` shows the project's loading screen, if it has one.

### Configuration

| Key | Default | Meaning |
|---|---|---|
| `loading.budget_ms` | 4.0 | render-thread finalizing time per frame |
| `loading.workers` | hardware threads - 2, at least 1 | decode pool size |
| `loading.scene` | empty | loading screen at startup and for `genie.scene.load()` |

### Editor

The editor's scene is the active one, and opening stays synchronous. In play
mode `load_async` and `set_active` work as in game mode and the Game view
follows the active scene. Stop restores the edited scene, makes it active and
cancels any job.

## 7. Design decisions

- **One active scene.** Simulating several scenes as one world was rejected:
  physics, draw order, object ids, navigation and the editor all assume one.
- **The engine performs the switches**, since the script that asked for the
  load stops with its scene.
- **Release on leaving a scene**, not pause: no manager has to hold state for
  scenes it does not tick.
- **A separate `load_async`**; `load()` callers rely on the scene existing on
  return.
- **Decode on workers, upload on the render thread.** Shared GL contexts are
  platform dependent and unavailable in the browser.
- **Hold the start, not each user of an asset.** Navigation baked in `on_start`
  from a tileset still loading gave an empty grid, and balls spawned in
  `on_start` a gray square for some frames. Making every such reader wait or
  retry was rejected: each new one would have the same hole.
- **Guess from script text** rather than ask for a list: games spawn what
  their scripts name, and a list would be forgotten. A wrong guess costs one
  load.
- **Preload through existing caches.** A genie renderer method inserts
  decoded pixels into the cache `get_or_load_texture()` reads, so draw code
  and wish are unchanged.
- **A fixed worker pool**, not one `std::async` thread per asset.

## 8. Constraints and invariants

- Only the render thread touches the renderer, live sounds and the script VM.
- Workers hold no session lock and no strong reference to a manager (the
  self-join hazard in spec/03_assets).
- Session destruction cancels jobs and joins the pool without deadlock.
- Worker exceptions become `failed` or a failed asset.
- Scratch scenes (thumbnails, prefab edit mode) must keep working without
  being the game's active scene.
- Before workers deserialize scenes, confirm bison's class registry and the
  component factories are safe against concurrent use by the render thread.
  Bison changes are allowed for this project; follow the commit and submodule
  steps in CLAUDE.md.
- wasm: size the Emscripten pthread pool for the workers.

Known remaining cost: physics bodies, script instances, tilemap chunks and
navigation are built on the first frame of the new scene, while the loading
screen has just left. Measure; move work into `finalizing` only if the hitch
is visible.

## 9. Testing

- Only the active scene ticks; switching releases and rebuilds state; two
  scenes with equal `"name"` fields do not share physics state.
- Loader states, event order, monotonic progress, cancel, supersede, failure
  restoring the previous scene, `activate` false.
- Frames advance while a fake asset load is blocked (no wall-clock
  assertions).
- Drawing the loaded scene causes no further decode.
- Dependency coverage of every demo scene.
- With every worker blocked, a scene does not start and the old one stays
  shown; it starts once its assets are loaded or failed.
- A demo loading screen with a progress bar, screenshotted mid-load on both
  backends.

## 10. Not yet moved off the first frame

Fonts, sprite-shader and post-effect pipelines and script compilation still happen
at first use on the render thread. Sounds need no preload: they are opened
with miniaudio's `ASYNC | STREAM` flags.
