# Performance panel

Shows where each frame's CPU time goes, what the scene costs to draw, and what
to change. Design: [spec/38_performance_panel](../spec/38_performance_panel/DESIGN.md).

## Opening it

| Where | How |
|---|---|
| Editor | Window > Performance (docks beside Log and Assets). |
| Player | F3 cycles hidden, compact, full; `--perf` starts compact. |
| Over RMI | the `performance` manager: `start`, `get_stats(window)`, `start_capture(label)`, `stop_capture`, `stop`. |
| MCP agent | `get_performance_stats` ([mcp.md](mcp.md)). |

Data is collected only while something asks for it, so a hidden panel costs
almost nothing. The history is cleared on Play, Stop and scene changes. Only
drawn frames are sampled: an idle editor adds none.

## Reading it

- **Headline:** FPS, the FPS of the slowest 1% of frames, the median frame
  time and the share of frames over budget.
- **Graph:** CPU milliseconds per frame, stacked by group, with the budget
  line. The budget starts at `1000 / render.fps` and can be edited.
- **Table:** each group and system with the last, average and P10 to P99 times
  over the window (120, 600 or 1800 frames). `P90 = 4` means 9 frames in 10
  took 4 ms or less.
  - Times are self time: a script run by a physics collision counts under
    scripts only.
  - **Work** is the CPU time of the frame; **Present** is time spent handing
    the frame to the GPU or waiting for it; **Idle** is the frame cap's sleep.
  - **Work without UI and editor** is what the exported game would still
    cost: the editor's own interface is in the "UI and editor" group (and so
    is a game's own UI).
  - **Other** is work no system claims.
- **Pause** freezes the display to inspect a spike.
- **View** limits render times and counters to the Scene or Game viewport.

## Memory usage

Two stacked bars show what holds memory now, by category: textures, fonts,
render targets, geometry, audio, video, scripts and other. Click a segment or
its legend entry to list that category's 15 largest consumers.

- **System memory** is the whole process. What no category claims (code,
  drivers, engine objects) is **Other**.
- **GPU memory** is what genie's renderer allocated; the driver's own use and
  the swapchain are not in it.
- **Scripts** is the Python heap plus, per script, what the engine keeps for
  its instances. Objects that scripts spawn are engine objects, so they count
  as **Other**.
- Sizes of audio streams, draw lists, buffers and script instances are
  estimates.
- **Other** follows the number of live objects (about 12 KB per simple sprite
  object) and moves up and down a little as script garbage is collected. If it
  keeps growing with the same objects, see
  `spec/69_memory_management/REPORT.md`, section 7.

Set a budget to see how much of it is left (the bar is then the budget).

## Script garbage collection

The "Script garbage collection" row is the time spent freeing what scripts no
longer use. A collection spans several frames: one looks for the garbage, the
next ones free it for about 0.5 ms each. If its maximum is high, scripts keep
much data alive: the search takes about 1 ms per 10 MB of "Python heap" (see
the memory section). A script that creates tens of thousands of objects in one
frame can also start a search by itself, which counts as script time.

## Atlas coverage

The "Atlas coverage" section lists the project's baked atlases, the one
wasting most memory first: page size and count, the share of pixels inside
sprites and the memory the unused pixels take. Click an atlas to open its map
in the Inspector; "Rescan" reads the files again after a rebake.

The Inspector shows the same map under "Atlas coverage" for any selected
atlas image: sprites, their padding (amber) and unused space (magenta).
Hover a sprite for its name and size, click it to select it.

Pages shrink to the smallest rectangle with power-of-two sides that fits, up
to the atlas's "Max Page Width" and "Max Page Height". Waste that remains
usually comes from the last page of a multi-page atlas.

## Sections

A section is updated while it is open.

| Section | What to watch |
|---|---|
| Advice | Problems found over the window, most severe first, each with the number behind it. Needs 30 frames. In the editor, the game is judged without the editor's own interface. |
| Scene | Objects, drawable and visible after culling (approximate for drawable), tiles, glyphs, per-layer counts. |
| Draw | Draw calls (full-screen, shadow and post passes included), GPU submits (`sdl3_gpu`; a handful per frame), render passes, triangles, batch breaks by cause, overdraw (1 = each pixel once), GPU time (`sdl3_gl` desktop only). |
| Textures & memory | Textures bound and resident, texture and render-target memory, assets loading, process memory (Windows, Linux). |
| Particles, physics & logic | Emitters, particles, bodies, contacts, substeps, nav tasks pending (path requests and bakes waiting on the navigation thread: a growing number means requests outpace it), scripts, coroutines, sounds, videos. |
| Lights & post | Lights, shadow lights and casters, lights dropped by the shadow limit, post passes. |
| Scripts, effects & background | The costliest scripts and post effects by name; work on other threads per frame: asset and video decoding, and editor panels updating (a long update also makes the next frame wait). |

## Configuration

Project settings or the `--config` file:

| Key | Default | Meaning |
|---|---|---|
| `perf.key` | `F3` | The player's shortcut. |
| `perf.allow` | `true` | `false` disables the player overlay in a shipped game. |
| `perf.trace_dir` | `profiles` | Where traces are written (relative to the project; to the temp directory for a packaged one). |
| `perf.texture_budget_mb` | `512` | Texture memory that triggers advice. |
| `perf.memory_budget_mb` | `0` | System memory budget of the usage bar (0: none). |
| `perf.gpu_memory_budget_mb` | `0` | GPU memory budget of the usage bar (0: none). |
| `render.batch_textures` | `16` | Textures one draw of the geometry pass may sample (2-16). 1 draws once per change of texture, to compare against. |
| `render.stream_textures` | `true` | An image no scene load brought (a spawned prefab's, one set by a script) is decoded in the background and appears some frames later; off, it is decoded on the spot, which can stall a frame. Always off with `--exit_after_frames`. |
| `render.keep_textures` | `false` | Keep every texture once loaded. |
| `render.texture_idle_seconds` | `10` | A texture nothing drew for this long, and no loaded scene lists, is released; it is loaded again when used. |
| `physics.step_rate` | `60` | Physics steps a second (30 to 7680). Small, fast bodies need more ([scripting.md](scripting.md#rigid-bodies-from-scripts)); the cost of physics grows with it. |
| `physics.units_per_meter` | `1` | World units in about a metre ([scripting.md](scripting.md#physics-in-pixels)). |
| `physics.layers` | `[]` | Names of the collision layers besides `Default`, 32 at most ([scripting.md](scripting.md#collision-layers)). |
| `physics.workers` | `1` | Threads that solve each physics step, the main one included (0: min(cores - 1, 4)). Pays only for worlds of many thousands of awake bodies; results are identical with any count. |
| `perf.advice.*` | | `draw_calls` 200, `batch_breaks` 50, `overdraw` 4, `particles` 5000, `top_cost_share` 0.2, `script_ms` 2, `hitch_ratio` 2, `hitch_min_ms` 4, `present_share` 0.5. |

## Capturing a trace

Press **Capture trace**, reproduce the problem, press **Stop capture**, and open
the file the panel names in <https://ui.perfetto.dev>. Slices are named after
the systems in the table.
