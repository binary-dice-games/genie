# Performance of an arcade level in the browser

Level 3 of `examples/arcade` ran poorly in the WebAssembly player on an Android
phone, most of all with every monster awake, seen or not. This is where the time
went, what was changed, and what it gained. It builds on
`spec/72_block_shapes_performance/REPORT.md` and `spec/23_scripting/DESIGN.md`.

## 1. Result

JavaScript time per frame on the browser's main thread: Chromium on a desktop
machine, a 320 x 180 canvas, a software GPU in another process.

| Level 3 | Before | After |
|---|---|---|
| no monsters | 26.6 ms | 6.8 ms |
| as it is played | 35.3 ms | 9.1 ms |
| 28 monsters, all awake | 38.7 to 41.5 ms | 8.0 to 9.0 ms |
| 28 awake, processor slowed down four times | 183 to 211 ms | 51 to 52 ms |

By system, 28 awake, with the profiler running (it slows small calls down):

| | Before | After |
|---|---|---|
| Scripts | 19.0 ms | 2.4 ms |
| Vision and fog of war | 6.0 ms | 2.1 ms |
| Building the geometry | about 5 ms | 2.0 ms |
| ImGui asking WebGL for its state | 4.3 ms | 0 |
| Physics | up to 0.8 ms | 0.4 ms |

Pathfinding was never a cost (0.02 ms). The slowed-down run is no phone: a real one
has not been measured yet.

## 2. Findings and fixes

1. **The watchdog's clock.** PocketPy asks for the time after every bytecode. In a
   browser the answer leaves WebAssembly and costs more than the bytecode: 11.6 of
   19 ms. The real clock is now read every 256th time, so an endless loop is still
   stopped, up to 255 bytecodes later (`src/scripting/pocketpy_alloc.cpp`).
2. **State copies.** Every instance's public attributes were copied after every tick
   for `script_state()`, which only tools call. They are now read when asked for.
3. **The vision map** tested every light of the scene for every cell near any of them,
   twice. A cell now asks the sources in reach of it, once (`src/vision/vision_manager.cpp`).
4. **ImGui's backend** saves and restores the GL state with about twenty questions per
   frame. Under WebGL each waits for the GPU process. genie sets all state itself, so
   the browser build answers them with constants (`src/render/imgui_gles_backend.cpp`).
5. **Blocks outside the screen.** A 16 x 16 chunk in view was sorted and drawn whole:
   11,196 triangles at the start of the level, now 4,904. Each block is tested against
   the screen (`face_view::screen`). The order of blocks also allocates a quarter as
   often, which made sorting 4 to 23 percent faster in `genie_bench_blocks`.
6. **Resolution.** `render.max_resolution` limits the pixels of a game view
   (`docs/platforms.md`): a 2400 x 1080 native window took 195 ms on a software GPU and
   105 ms with 720. It changes nothing in a phone's browser, see section 3.
7. **Fog of war shader:** places never seen skip the blur.
8. **Performance panel:** the engine's own share of script time is an entry, "Running
   scripts". Before, the entries did not add up to the system.

**Not done: keeping the built quads from frame to frame** (GEO-6 of spec 72), which the
analysis proposed. Leaving out what is off screen removed more than half of that work, and
what remains is 2 ms with the profiler on. A cache would have to know of every change to
a map, its tiles, lights and view. Measure again before building it.

## 3. Open

- **A browser on a dense screen draws game views in CSS pixels.** An emulated Pixel 7 (canvas
  2265 x 945) renders the level with 861 x 358 and scales it up. That is cheap and soft.
  Drawing sharper needs the view's size in device pixels, with `render.max_resolution`
  as its limit.
- Frame rate on a real phone and a real graphics card.

## 4. How nothing else changed

The block benchmark gives the same hash of its output in all 24 combinations of shape, view
and levels. Tests compare the vision map with the sight queries in every cell, and check in
every view direction that no block with a corner on the screen is left out.
