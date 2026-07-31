# genie — Known Issues

## Table/popup content intermittently fails to render or crashes (render-thread race)

**Status:** confirmed, reproducible, root cause not yet located. Affects any
window with dynamically-built `Table`/`MenuButton` content (the Hierarchy
window is the current example) — likely a `wish`-level (possibly
`bison`-level) bug, not specific to any one genie window.

### Symptom

The Hierarchy window (`src/editor/hierarchy_window.cpp`) sometimes renders
with an empty scene tree and a "Create" button whose popup menu never opens,
even though the underlying data is correct. In the worst case the process
segfaults shortly after a successful render.

### What's ruled out

`hierarchy_window`'s own row-building logic is correct. Confirmed via:
- The full `genie_editor_hierarchy_window_tests` suite passes (these drive
  `on_event()` directly, bypassing rendering).
- Live inspection (see "How to reproduce" below) shows
  `rebuild_table_rows()` reliably builds all 9 expected rows into the
  `Table`'s `"children"` field every time, and `refresh_children_order()`
  (wish's `ui_element.cpp`) correctly sees all 9 at that point.

`bison::synchronized<T>`/`context_wlock`/`context_rlock` (the locking
primitives) look correct on inspection — textbook `std::shared_mutex` wrapper,
no obvious bug. `standalone::render_loop()` (`extern/wish/src/standalone/
standalone.cpp`) takes an **exclusive** `context_wlock` for the entire render
pass (`render_session()` + `service_automation_queries()`), and RMI dispatch
(`on_before_dispatch()`/`on_after_dispatch()`) also takes an exclusive
`context_wlock` for the whole call — these should be mutually exclusive
regardless of which OS thread does the dispatching, and `bison::rmi::
standalone` confirms all RMI calls funnel through **one** dedicated worker
thread (`src/rmi/standalone/standalone.cpp`), not one thread per call.

### Evidence gathered

Using temporary `fprintf` instrumentation in `render_table()`/
`render_menu_button()` (`extern/wish/src/imgui/imgui_ui_renderer.cpp`) and
`rebuild_table_rows()` (`src/editor/hierarchy_window.cpp`), comparing
`std::this_thread::get_id()` hashes and the `Table`'s `"children"` field's
actual key set across writes and reads:

- The write path (`rebuild_table_rows()`, driven by RMI dispatch) and the
  read path (`render_table()`, driven by the render loop) run on
  **different OS threads**, as expected.
- Across repeated runs, three distinct outcomes were observed for the exact
  same code path, with no code change between runs:
  1. Clean: `raw_children=9 order_entries=9 rows_rendered=9` — correct.
  2. Corrupted: `render_table()` reads `raw_children=3` (only keys `0 1 2`
     present in the `"children"` field, plus two reserved/named keys) while
     `order_entries=9` (the `__children_order__` cache, built moments
     earlier from the same object, correctly saw 9). `rows_rendered` then
     stays `0` forever, with no further mutation happening.
  3. Crash: after a **fully correct** render (`raw_children=9
     rows_rendered=9`), the process segfaults on the very next frame inside
     `ImGui::TableNextRow` (`extern/imgui/imgui_tables.cpp:2066`,
     dereferencing `table->IsLayoutLocked`), on a freshly-spawned thread
     distinct from both the RMI worker thread and the thread that just
     rendered successfully.

This nondeterminism (same code, different outcomes depending on timing) is
the signature of a genuine data race, not a logic bug — `dynamic::size()`
computes "highest positional index + 1" from the field map directly
(`extern/bison/src/bison/bison_object.hpp`), so `raw_children=3` means keys
`3`..`8` were genuinely absent from the map when read, not a size()
computation error.

### Leads not yet exhausted

- `dynamic`'s `operator[](key_t) const`/`findField()` mutate a `mutable
  field_lookup_` cache even on notionally "read" calls (see
  `bison_object.hpp` around line 942-958) — worth checking whether any code
  path reaches these under a **shared** (`rlock`) rather than exclusive
  (`wlock`) context, which would allow two concurrent "readers" to race on
  that mutable cache. Everywhere checked in this investigation used `wlock`,
  but not every call site was audited.
- `asset_manager::load()` (`src/assets/asset_manager.cpp`) spawns one
  `std::async` thread per asset (the demo scene loads ~8 textures at
  startup, consistent with the thread churn observed in the crash logs) and
  properly `context_wlock`s its one known mutation — but wasn't fully
  audited for anything else it (or `texture_asset::load_contents()`, which
  looked clean) might touch outside that lock.
- The crash is specifically inside ImGui's own table code touching
  `GImGui->CurrentTable` — worth checking whether **any** code path calls
  an ImGui function (`Begin*`/`End*`, `SetScrollY`, etc.) from outside the
  render thread while holding no lock that would exclude the render loop.

### How to reproduce

This environment ships none of genie's build dependencies pre-installed;
getting a live repro running took most of the investigation time. Notes for
next time:

```sh
# Missing system packages this environment needed (Ubuntu/Debian):
apt-get install -y glslc libx11-dev libxext-dev libxrandr-dev libxcursor-dev \
    libxi-dev libwayland-dev libxkbcommon-dev libgl1-mesa-dev libgles2-mesa-dev

# git submodule update --init --recursive fails partway through (a nested,
# unused libjxl dependency, skcms, is blocked by network policy) -- harmless
# to ignore, since SDLIMAGE_JXL defaults OFF and never builds that subtree.
git submodule update --init --recursive   # will report one failure; fine

cmake -S . -B build -DWISH_ENABLE_AUTOMATION=ON -DWISH_ENABLE_WEB=ON \
    -DWISH_ENABLE_SDL3=ON -DGENIE_ENABLE_SDL3_GPU=OFF -DGENIE_ENABLE_SDL3_GL=OFF \
    -DGENIE_ENABLE_WEB_DEFERRED=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build --target genie -j4
```

A plain foreground run of `build/app/genie --renderer web_deferred
--web_port 8099` in this headless container segfaults almost immediately for
an unrelated reason (best guess: SDL3 video-subsystem init in a display-less
container) — run it under gdb instead, which reliably avoids that early
crash and lets it serve requests normally:

```sh
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
  gdb -q -batch -ex run --args ./build/app/genie --renderer web_deferred --web_port 8099
```

The Python `AutomationClient` (Playwright) could not reliably drive this
particular app: headless Chromium with the `swiftshader` software GL
fallback appears to choke on the deferred renderer's large (~64 MB)
per-frame payload, and `window.wish.ready` never resolves. Talking the wire
protocol directly over a raw WebSocket (see `src/automation/DESIGN.md` and
`resources/embedded/web/client.js` for the `QUERY_TREE`/`TREE_SNAPSHOT`/
`INPUT` envelope format) worked reliably and is the recommended approach
for this app specifically — it also made it trivial to add the
thread/address instrumentation described above.
