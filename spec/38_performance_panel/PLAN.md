# 38_performance_panel — implementation plan

Design: [DESIGN.md](DESIGN.md). Follow the steps in order, update this plan
before diverging, and tag each step with its result when done. Every step ends
with its tests passing.

## Step 1 — Collector and statistics

**Goal:** the engine-independent core (DESIGN 2, 5.1).

**Deliverables:** `src/perf/perf_monitor.*`, `perf_stats.*`; system and counter
enums; `GENIE_PERF_SCOPE` with bison `scoped_slice`; ring buffer; collection
reference count; idle-gap rule; `src/CMakeLists.txt`.

**Tests:** `src/perf/tests/`, with an injected clock: self time of nested
scopes; rows plus Other equal `work_ms`; nearest-rank percentiles including
empty and one-sample windows; ring wrap; off-thread scopes go to Background;
disabled collection records nothing; idle gaps excluded only when not running.

**Result: done.** `genie_perf_tests` passes.

## Step 2 — System instrumentation

**Goal:** CPU time for every row of DESIGN 2.2.

**Deliverables:** scopes in `update_session()`, the stages of
`render_viewport_deferred()`, script callbacks (with per-asset attribution),
post effects (per effect), `scene_loader::pump`, thumbnails; frame boundaries
and present time in both backends; background scopes for asset/video decode,
audio mixing and RMI dispatch.

**Tests:** run a mock-renderer frame with physics, a script and particles: each
row is recorded; a script run from a collision callback counts under scripts
and not physics; script attribution names the asset.

**Result: done**, with deviations: no background time for audio mixing
(miniaudio gives no hook) or RMI dispatch (`wish::server`'s dispatch hooks are
private; exposing them needs a wish change); present time is begin/end brackets
because SDL_GPU also waits mid-frame; video decode covers video packets only; no
dedicated collision-callback attribution test (the collector's nested self-time
test covers it). `genie_perf_render_tests` passes.

## Step 3 — Counters

**Goal:** every counter of DESIGN 3.

**Deliverables:** counting in `genie_ui_renderer.cpp`, `shadow_pass.cpp`,
`post_processing.cpp`; per-layer object counts; manager count accessors;
backend texture, target and UI draw statistics; process memory; GL timer query.

**Tests:** `mock_deferred_renderer` scenes with known content: total and visible
objects with some off screen; draw calls and each batch-break cause; overdraw
of two full-view quads is 2; lights and dropped shadow lights. GL timer query:
reports a value on `sdl3_gl` or "unavailable", never blocks.

**Result: done**, with deviations: scene `draw_calls` includes full-screen,
auxiliary, shadow and post draws; `objects_drawable` is approximate; the GL
timer query has no test yet (check in step 9).

## Step 4 — Advisor

**Goal:** DESIGN 4.

**Deliverables:** `src/perf/perf_advisor.*` with the rule table and
`perf.advice.*` overrides.

**Tests:** for each rule a summary that triggers it and one just below the
threshold; a healthy summary gives no advice; one spike does not fire a
percentile rule.

**Result: done.** The `perf.advice.*` overrides are read by the caller
(`performance_thresholds()` in step 5), keeping `src/perf/` free of engine code.

## Step 5 — Bison interface, capture and MCP

**Goal:** DESIGN 5.5.

**Deliverables:** `__GeniePerformance` registration and `find_manager` entry;
`enable_profiling()` in the app and the capture callback; MCP
`get_performance_stats`; `docs/mcp.md`.

**Tests:** over RMI, `start`, render frames, `get_stats` returns the documented
fields; releasing the last reference (or disconnecting) stops collection;
capture writes a non-empty trace containing a system name; capture without
`enable_profiling()` fails with an error; MCP tool call adds no undo entry.

**Result: done.** `genie_performance_manager_tests` and `genie_mcp_tests`
pass. Found: `asset_manager` holds its session strongly, so a disconnected
session's context is never destroyed (predates this project, not fixed);
collection is released in `on_session_destroyed` instead.

## Step 6 — ImPlot and the panel

**Goal:** `PerformanceWindow` (DESIGN 5.4, 6).

**Deliverables:** ImPlot context in both backends;
`src/editor/performance_window.*`; the pump's `on_editor_perf` event.

**Tests:** `src/editor/tests/test_performance_window.cpp`: rows and counters
fill from injected samples; cumulative graph series; pause freezes; window,
view and budget controls; no refresh without new frames. Screenshot a `Plot`
on both backends to prove the context works.

**Result: done**, except the `Plot` screenshot on both backends, moved to step
9 (it needs the panel reachable in the app). The budget starts from
`render.fps`; table rows are stamped once and updated in place; the panel's own
cost is the time the backends spend drawing its window (`render_session`).
`genie_editor_performance_window_tests` passes.

## Step 7 — Editor integration

**Goal:** the panel docked in EditorShell.

**Deliverables:** dock tab, Window menu item, layout version bump, release on
hide, history cleared on Play/Stop; update `spec/21_editor_ux/DESIGN.md`.

**Tests:** extend `test_editor_shell.cpp`: tab and menu item exist; toggling
changes the collection count; Play clears history; an idle editor with the
panel open stops drawing frames.

**Result: done.** The panel is hidden until Window > Performance opens it, so
the editor does not collect by default; Reset Layout hides it again. Play/Stop
clearing is tested in `genie_perf_render_tests` (the collector's owner), not in
the editor shell tests.

## Step 8 — Player integration

**Goal:** the panel in `GameShell`.

**Deliverables:** F3 cycle, compact view, `--perf`, `perf.key`/`perf.allow`,
event pump in game mode, history cleared on scene change.

**Tests:** shortcut cycles the three states; `--perf` starts compact;
`perf.allow: false` ignores both; option parsing in `test_app_options.cpp`.

## Step 9 — Verification and documentation

**Goal:** confirm the numbers and the overhead on real content.

**Deliverables:** `docs/performance.md` (reading the panel, each counter, the
advice, capturing a trace); rows in `README.md`'s documentation table and
`docs/examples.md` (`--perf`); updated `spec/INDEX.md` status.

**Tests:** screenshots of editor and player on demo scenes with both backends;
compare scope times with a Perfetto capture of the same run; measure frame time
with collection off, on, and panel visible against DESIGN 7; `wasm` build runs.

## Completion criteria

- Editor and player show the graph, the percentile table, the counters and the
  advice described in DESIGN.md on `sdl3_gl` and `sdl3_gpu`.
- System rows plus Other equal the measured frame work.
- The same summary is readable over RMI and MCP, and a trace opens in the
  Perfetto UI.
- Overhead limits of DESIGN 7 are met and recorded here.
- All tests pass and the documentation is updated.
