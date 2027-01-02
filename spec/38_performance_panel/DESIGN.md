# 38_performance_panel — runtime performance panel (editor and player)

Builds on [../21_editor_ux/DESIGN.md](../21_editor_ux/DESIGN.md) (EditorShell,
GameShell, docking, play mode), [../07_rendering/DESIGN.md](../07_rendering/DESIGN.md)
(pipeline, backends, batching, culling) and
[../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md)
(client/server, every capability a bison field or method).
**Status: implemented.** Implementation steps: [PLAN.md](PLAN.md).

## 1. Purpose and scope

A game designer must be able to answer, from inside genie: is my game fast
enough, which system costs the most, are there hitches, and what in my content
should I change. The panel is available in the editor and in the player.

In scope:

- CPU time per frame per engine system, as a stacked history graph, with
  P10/P25/P50/P75/P90 (plus P99 and max, which show hitches).
- Counters: FPS, objects before and after culling, draw calls, textures,
  memory and per-system workload.
- Attribution to content: which script, post effect or layer is expensive.
- Advice derived from the numbers.
- Perfetto trace capture for deep analysis.
- The same data over RMI and MCP.

Not in scope:

- GPU time per pass on `sdl3_gpu` (SDL_GPU has no timestamp queries).
- User-defined markers from scripts.
- A built-in trace viewer (use https://ui.perfetto.dev/).
- Comparing or storing runs across sessions.
- Remote profiling of a player from another machine.

## 2. Measurement model

### 2.1 Frame

One sample is one drawn frame of `wish::server`'s render loop, delimited by
the genie renderer's `begin_frame()` and `end_frame()`.

| Value | Meaning |
|---|---|
| `interval_ms` | begin-to-begin of consecutive frames; FPS = 1000 / interval |
| `work_ms` | begin to end, without the present call |
| `present_ms` | the swap/submit call: GPU back-pressure and vsync |

The render loop's own fps cap and sleep happen outside the frame, so
`interval - work - present` is shown as **Idle**. A game capped at 60 FPS with
`work_ms` of 3 therefore reads as having large headroom, which is the point.

The editor draws on demand. While the simulation is not running, an interval
above 250 ms is an idle gap, not a slow frame: it is excluded from FPS and
interval statistics. While running, every interval counts.

`update_session()` runs once per drawn frame, so one sample holds exactly one
simulation tick (or none while paused or stopped).

### 2.2 Systems

| Chart group | Systems (table rows) | Measured around |
|---|---|---|
| Logic | scripts, script garbage collection, coroutines | `script_manager::tick`/`late_tick` and event callbacks, `script_vm::step_garbage_collection`, `coroutine_manager::tick` |
| Physics | physics | `physics_manager::tick` |
| Animation | property animation, sprite animation | the two managers' ticks |
| Particles | particle simulation | `particle_manager::tick` |
| Render | cull & sort, geometry build, geometry pass, shadows, lighting, post-processing | stages of `render_viewport_deferred()` |
| Other simulation | input, audio, navigation, video, loading | the matching ticks and `scene_loader::pump` |
| UI & editor | ImGui widgets, UI submit, thumbnails, editor overlays, performance panel | the rest of the frame's UI work |
| Other | unattributed | `work_ms` minus every row above |

Rules:

- **Self time.** Scopes nest (a collision callback runs a script inside the
  physics tick). A child's time is subtracted from its parent, so rows add up
  to `work_ms` and nothing is counted twice.
- **Frame thread only** for the table. Work on other threads (asset decode,
  video decode) does
  not add to `work_ms`; it is listed separately as **Background**, in ms of
  that thread's time per frame. So is the time editor panels take to
  handle events (`editor_panels`, measured by `dispatch_scope`): they hold the
  session lock, so a long one stalls the frame thread.
- **Several viewports** (Scene and Game) add up. A view selector limits render
  rows and render counters to one of them.
- The panel's own cost is a row of its own and is never hidden or subtracted.

Time the frame thread waits for the session lock inside wish's render loop is
not instrumented and lands in **Other**.

### 2.3 Statistics

Percentiles use the nearest-rank method over a rolling window of frames:
120, 600 (default) or 1800. They are computed per row and for the frame
totals. A skipped system counts as 0 ms in that frame. Per-row percentiles do
not add up to the frame percentile; the panel's tooltip says so.

**Budget** is 1000 / `render.fps` (16.7 ms when uncapped), editable in the
panel. The header shows the share of frames over budget.

## 3. Counters

Counters are per frame; the panel shows the latest value, and min/max over the
window in the tooltip.

| Group | Counters |
|---|---|
| Frame | FPS, 1% low FPS, frame ms, budget used, frames over budget |
| Scene | objects total, objects visible after culling, culled %, cells drawn, tiles drawn, text glyphs; the same objects total/visible per layer |
| Draw | scene draw calls, UI draw calls, render passes, triangles, vertices, batch breaks by cause (texture, shader, shader parameters), estimated overdraw (summed sprite screen area / view area) |
| Textures & memory | textures bound this frame, textures resident, texture bytes (estimate), render target bytes, assets still loading, process resident memory |
| Particles | emitters, live particles, particles drawn |
| Physics | bodies, triggers, contacts, fixed sub-steps this frame |
| Lights & effects | lights total and in view, shadow lights, shadow casters, shadow lights dropped over the limit of 4, post passes |
| Logic & audio | script instances, running coroutines, playing sounds, playing videos |

"Objects total" counts every object of the active scene; "visible" counts
distinct objects returned by the per-layer quad-tree query. Objects with
nothing to draw are not "culled": the percentage is over drawable objects.

**Attribution** lists, each as top 10 by average ms: script assets (all their
callbacks), post effects (their passes, CPU submission time) and, as
"Running scripts" of kind `engine`, what the script system spends outside any
script: finding instances, resolving parameters, calling.

## 4. Advice

`perf_advisor` is a pure function from a window summary to a list of
`{severity, message, evidence}`. Each message names the cost, the number that
triggered it and a concrete change. A rule fires only if true for the window
as a whole (percentiles), not for one frame.

| Trigger | Advice |
|---|---|
| P90 work over budget | names the largest group, then its specific rule. In the editor (`in_editor`), the work and the groups are those without "UI and editor"; if that group is what exceeds the budget, an informational entry says so and names the game's largest group |
| P99 above 2 x P50 | hitches: check loading, spawn bursts, script spikes; capture a trace |
| draw calls high, batch breaks mostly texture | pack those images into one atlas |
| batch breaks mostly shader or parameters | share shaders and atlases; give grouped sprites the same sort position |
| overdraw above 4 | trim large transparent sprites, remove covered layers |
| many particles and particles a top cost | lower spawn rate or lifetime; particle collision off |
| shadow rows a top cost, or lights dropped | fewer `cast_shadows` lights and sprites; hard shadows |
| post-processing a top cost | disable or lower effects; lower internal resolution (names the costliest) |
| one script above 2 ms average | names the script: move per-tick work to events or coroutines |
| physics a top cost | fewer dynamic bodies, sleeping bodies, simpler shapes |
| present above 50% of budget and over budget | likely GPU bound: resolution, overdraw, post effects (if vsync is on, says it may be vsync) |
| texture bytes above `perf.texture_budget_mb` (512) | smaller or fewer atlas pages |

Thresholds are constants in one table in `perf_advisor.cpp`, overridable under
`perf.advice.*` in the configuration.

Measurements taken in the editor include editor cost (UI, overlays,
thumbnails). The panel states this and suggests confirming in the player.

## 5. Architecture

```
engine systems / renderers ── PERF_SCOPE, counters ──> perf_monitor (process-wide)
                                                         │  ring of frame_sample
             performance_window (editor tab, player) <───┤
             __GeniePerformance (RMI) / MCP tool <───────┘
PERF_SCOPE ──> bison scoped_slice ──> .perfetto-trace (while capturing)
```

### 5.1 `src/perf/` (new, no dependencies on other engine code)

- `perf_monitor.hpp/.cpp`: process-wide collector, like the engine log
  (`genie_log`), because the frame and renderer are process-wide.
  `begin_frame()`/`end_frame()`, `add_counter(id, n)`, `scope`, a fixed ring
  of 1800 `frame_sample`s, `snapshot(window)`.
- `perf_stats.hpp/.cpp`: percentiles and window summaries (pure).
- `perf_advisor.hpp/.cpp`: section 4 (pure).

Systems and counters are enums, so a sample is a fixed-size struct and the hot
path does not allocate. Attribution entries (script and effect names) are
interned once into an id.

Collection runs only while someone needs it (reference count: a visible panel,
an RMI/MCP subscriber, a capture, or `--perf`). When off, a scope costs one
relaxed atomic load. History starts when collection starts.

### 5.2 Instrumentation and bison

`GENIE_PERF_SCOPE(system)` does two things: it times the scope for
`perf_monitor`, and it holds a `bison::rmi::profiling::scoped_slice` with the
system's static name, so the same markers appear in Perfetto traces. Counters
are also emitted with `BISON_TRACE_COUNTER` while capturing.

*Why not only bison's markers:* bison's recorder hands out encoded protobuf
batches on a background thread, for files and RMI. It has no in-process
aggregation, and decoding our own trace to draw a graph would be wasteful.
This design needs **no bison change**.

*Why `scoped_slice` rather than `BISON_TRACE_SCOPE`:* that macro pastes
`__LINE__` without expanding it, so two uses in one block fail to compile.
Fixing it is a separate, optional bison change to propose on its own.

### 5.3 Render statistics

- The renderer-independent counters (cells, runs, batch-break cause, overdraw,
  lights, casters, passes) are counted in `genie_ui_renderer.cpp`,
  `shadow_pass.cpp` and `post_processing.cpp`, so the mock renderer tests them.
- Both backends report what only they know: resident textures and bytes, render
  target bytes, UI draw calls (from `ImDrawData`) and the present time.
- `sdl3_gl` additionally reports total GPU frame time with `GL_TIME_ELAPSED`
  queries read two frames late (never stalling). It shows "n/a" on `sdl3_gpu`
  and WebGL2.

### 5.4 Prerequisite: ImPlot context

wish's `Plot` widgets need an ImPlot context. wish's own renderers create one;
genie's `sdl3_gpu_renderer` and `sdl3_gl_renderer` do not. Both must call
`ImPlot::CreateContext()`/`DestroyContext()` beside their ImGui context.

### 5.5 Public interface

A `__GeniePerformance` object, found like the other managers
(`find_manager`), per the "every capability is a bison method" decision:

| Method | Result |
|---|---|
| `start()` / `stop()` | add or release this caller's collection reference |
| `get_stats(window)` | `frame`, `systems` (last, avg, p10, p25, p50, p75, p90, p99, max), `counters`, `layers`, `attribution`, `advice` |
| `start_capture(label)` / `stop_capture()` | Perfetto trace; returns the file path |

The reference is also released when the session disconnects
(`on_session_destroyed`). The MCP tool starts collection on its first call and
keeps it for the session.

The MCP tool `get_performance_stats` returns the same summary (read-only, no
history entry), so an agent can profile and then edit.

**Capture** uses `rmi::server::start_capture_now()`/`stop_capture_now()`. The
genie app calls `enable_profiling()` before listening, with directory
`perf.trace_dir` (default `profiles/` under the project; under the system temp
directory for a packaged project, as captures are enabled before any session
sandbox exists). The context reaches the server through a
callback, as `on_quit_requested` does. Hosts that never enable profiling get
an error from `start_capture`; everything else works.

## 6. User interface

`performance_window` (`src/editor/performance_window.hpp/.cpp`, registered as
`"PerformanceWindow"`) is a `wish::form` like `log_window`, usable standalone.

```
[Pause] Window: [600 v]  View: [All v]  Budget: [16.7] ms   [Capture trace]
 FPS 58   1% low 41   Frame P50 9.1 ms   Over budget 3%
 ┌ stacked ms per frame by chart group, with the budget line ─────────────┐
 └─────────────────────────────────────────────────────────────────────────┘
 System        Last  Avg  P10  P25  P50  P75  P90  P99  Max
 > Advice      > Scene   > Draw   > Textures & memory   > Particles ...
```

- Graph: `Plot` with one `PlotShaded` per group, fed cumulative values and
  drawn from the top of the stack down; the budget is a reference line.
  Group colors are fixed and shared with the table.
- The graph has at most 600 points. A longer window shows the costliest frame
  of each run of frames, so spikes stay visible.
- Table: one row per system plus group subtotals and totals (work, work
  without the UI group, present, idle, interval), sorted within a group by P90.
- Sections are `CollapsingHeader`s. **Advice** is open by default. Only open
  sections are updated; one that opens is filled from the summary on display.
- **Pause** freezes the display (collection continues) to inspect a spike.
- Refresh is 4 Hz, driven like the Log panel by the server's pump with an
  `on_editor_perf` event. A refresh must not create frames in an idle editor
  (that would measure itself forever): it is sent only when a new frame was
  sampled since the last refresh, and frames caused solely by the refresh do
  not count as new.

**Editor.** A docked tab "Performance" beside Log and Assets, with a Window
menu item (`DockLayout` version bump). It is hidden until opened from that
menu, so the editor does not collect by default. Hiding it releases
collection. Play/Stop clears the history so edit-mode frames do not mix with
game frames.

**Player.** `GameShell` toggles it with F3 (`perf.key`), cycling hidden ->
compact (FPS, frame ms, small graph) -> full. `--perf` starts compact.
`perf.allow: false` disables it in a shipped game. It floats over the view and
the pump must run in game mode too. A scene change clears the history.

## 7. Constraints and invariants

- Disabled collection: no allocation, one atomic load per scope.
- Enabled collection, panel hidden: under 0.1 ms per frame on the demo scenes.
- No GPU readbacks, pipeline flushes or full scene walks for counters.
  "Objects total" comes from per-layer maintained counts.
- Counting never changes draw order or batching.
- Works in `wasm`; GPU time and process memory may show "n/a".

## 8. Memory usage

The panel draws a `MemoryBar` (`src/imgui/memory_bar.hpp`) for system memory
and one for GPU memory, split by `perf::memory_category`, and a table of the
selected category's largest items.

- **Items, not counters.** A `memory_item` (domain, category, name, detail,
  bytes) gives both the bar sums and the breakdown (`src/perf/memory_report.hpp`).
- **Two sources.** GPU resources belong to the render thread, so the backends
  publish them to `perf::memory_monitor` at most twice a second and only while
  a panel holds a reference (`publish_backend_memory()`). Engine subsystems
  belong to the session, so the panel reads them itself under its lock
  (`src/editor/memory_collector.cpp`).
- **Anonymous GPU resources** (video frames, glyph pages) are named by their
  creator with `memory_monitor::label()`, so the renderer interface does not
  change.
- **The system bar adds up to the process.** The remainder over the tracked
  items is "Other / Not tracked" rather than hidden.
- This relaxes section 7's "no full scene walks": the walk for tilemap and
  particle data runs only when the visible panel refreshes, not per frame.

Not tracked: loaded asset documents, physics worlds, decoder internals.

## 9. Atlas coverage

Atlas memory is wasted where pages are larger than their sprites need. Two
views show it (`src/editor/atlas_coverage.hpp` measures for both):

- **Which atlas:** the panel's "Atlas coverage" list, every `.atlas` of the
  project, baked on disk whether loaded or not. It is ranked by unused
  bytes, not by percentage: a small atlas at 1% wastes little. Clicking a
  row selects the atlas in the Inspector. Read on opening and on "Rescan"
  only, since it walks the resource folder.
- **Why:** the Inspector's "Atlas coverage" section of a selected atlas
  image, with an `AtlasCoverageMap` (`src/imgui/atlas_coverage_map.hpp`).

**Coverage** is the area of the image rects over the area of the pages.
Padding is counted apart from unused space, since it is deliberate.
Transparent pixels inside a rect count as covered: trimming frames, not
smaller pages, is what would remove them. The padding comes from the
`.meta`, as the manifest does not record it. Bytes assume RGBA8 without
mipmaps, albedo and normal pages both.
