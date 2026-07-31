# genie — Known Issues

## ~~Table/popup content intermittently fails to render or crashes (render-thread race)~~ — RESOLVED

**Status:** root-caused and fixed. Two independent, previously-unidentified bugs were
responsible; both are fixed as of this commit. See "Root causes found and fixed" below.
This section is kept (rather than deleted) so the investigation notes remain available if
a related symptom resurfaces.

### Original symptom

The Hierarchy window (`src/editor/hierarchy_window.cpp`) sometimes rendered
with an empty scene tree and a "Create" button whose popup menu never opened,
even though the underlying data was correct. In the worst case the process
segfaulted shortly after a successful render, inside `ImGui::TableNextRow`
(`extern/imgui/imgui_tables.cpp:2066`, dereferencing `table->IsLayoutLocked`
on a null `table`).

### Root causes found and fixed

#### 1. (Primary) `bison::dynamic::findField()` aliased a `dynamic_ptr` field's
   inherited default across every instance that never set its own value

**This is the cause of the reported Table/Hierarchy corruption and crash.**

`wish::ui_element`'s "children" field (registered once, at startup, by
`register_element()` in `extern/wish/src/ui/ui_elements/element.cpp`) has a
`dynamic_ptr` default value — a single, fresh empty `dynamic` constructed
*once* when the class registers, not per instance.

`bison::dynamic::findField()`'s "slow path" (searching the class prototype
chain when a field isn't set on the instance) caches the inherited field into
the instance's own `fields_` map by **copying the `field` object verbatim**
(`extern/bison/src/bison/bison_object.hpp`, `findField()`, around the
`fields_.insert(std::make_pair(name, itField->second))` line). Copying a
`field` whose active value is a `dynamic_ptr` only copies the `shared_ptr` —
the pointee (the actual `dynamic` object) is never cloned. So **every
instance that never explicitly sets its own "children" ends up with a
`dynamic_ptr` pointing at the exact same shared `dynamic` object** as every
other such instance, application-wide (not just other `Table`s — any two
"Element"-derived objects that both rely on the inherited "children"
default).

`hierarchy_window::rebuild_table_rows()`'s `Table` element (`kHierarchyLayout`
in `hierarchy_window.cpp` — its `"tree_table"` node has no `"children"` key in
the JSON, so it relies on the inherited default) mutates its "children" *in
place* — the normal way to populate a `dynamic_ptr` field:

```cpp
auto* children_p = table_ptr_->findField<dynamic_ptr>("children"_key);
auto& children = *children_p;
children->clear();
(*children)[static_cast<size_t>(row_idx)] = dynamic_ptr{table_row};
```

Because that `dynamic_ptr` is the *shared* class-prototype default, this
silently mutated **every other element in the running app that also never
set its own "children"** — including `genie::build_dock_container()`'s
`"__genie_dockspace"` `DockSpaceViewport` element (`app/main.cpp`), whose own
`"children"` is likewise never set. `render_dockspace_viewport()`
(`extern/wish/src/imgui/imgui_ui_renderer.cpp`) walks its node's `"children"`
generically via `for_each_child_ordered()` and calls `render_node()` on each
— so it ended up rendering the Hierarchy window's `TableRow` elements
directly, outside any `BeginTable()`/`EndTable()`. `TableRow`'s own render
function (`render_table_row()`, the "used when render_table_row is called
outside a render_table context" fallback) unconditionally calls
`ImGui::TableNextRow()`, which crashes when `GImGui->CurrentTable` is null —
exactly the reported crash. Depending on write/read timing and which other
"Element" happened to be sharing the same default at that moment, the visible
symptom varied between "some rows missing" (another element's rebuild
partially overwrote the shared container mid-observation) and the outright
crash — matching every previously-observed "three distinct outcomes, no code
change between runs" data point.

**Fix** (`extern/bison/src/bison/bison_object.hpp`, `findField()`): when the
inherited field being cached holds a non-null `dynamic_ptr`, clone it
(`dynamic::clone_ptr()`) before inserting into the instance's own `fields_`,
so each instance that inherits the default gets its own independent copy —
the same as if it had been given a fresh `dynamic_ptr` explicitly. Applied
identically to the standalone `bison` repo and the `wish`/`genie` submodule
checkouts (all three shared the same code before the fix).

Regression test: `bison_tests.cpp`'s
`InheritanceTest.InheritedDynamicPtrFieldIsClonedPerInstance` — two instances
of a class with a `dynamic_ptr`-valued inherited default; mutating one
instance's field in place must not be visible through the other.

#### 2. (Secondary, real, independently confirmed) `genie::asset` fields were
   read/written across threads with no synchronization

`asset_manager::load()` is documented to "never block" — it returns an asset
immediately and populates it (`load_contents()`) on a background
`std::async` task, so callers are expected to read/write a just-requested,
possibly still-loading asset's fields right away (see
`material_asset::resolved_shader()`'s "still-loading" handling, and
`app/main.cpp`'s `build_demo_scene()`/`build_deferred_demo_pair()`, which
call `asset_manager::load()` then immediately call `set_image()`/
`set_shader_name()`/set a `"color"` field on the very same object). Nothing
synchronized those two sides against each other: `bison::dynamic::findField()`
mutates a `mutable field_lookup_` cache even on notionally read-only calls,
so the background thread's `load_contents()` writes racing the calling
thread's immediate field reads/writes is a genuine data race, confirmed by
ThreadSanitizer (`std::_Hashtable`/`std::_Rb_tree` races inside
`bdg::bison::dynamic::findField()`, both sides rooted in
`asset_manager::load()`'s background task vs. `material_asset::set_image()`/
`set_shader_name()`/`app/main.cpp`'s direct field write).

**Fix:** `genie::asset` (`src/assets/asset.hpp`) gained a `std::shared_mutex`
plus `read_lock()`/`write_lock()` RAII accessors and a locked `state()`
helper. `asset_manager::load()`'s background task now holds `write_lock()`
for the whole `load_contents()` call and the `"state"` flip
(`src/assets/asset_manager.cpp`). `shader_asset`'s field accessors
(`param_count()`/`param_at()`/`texture_count()`/`texture_at()`/
`fragment_spv()`/`fragment_es300_source()`) and `material_asset`'s
(`set_shader_name()`/`resolved_shader()`/`set_image()`/`resolved_atlas()`/
`image_name()`/`atlas_path()`/`rebuild_shader_bindings()`, plus a new
`set_color()` replacing a raw field write in `app/main.cpp`) now take
`read_lock()`/`write_lock()` around every touch of a possibly-still-loading
asset's fields.

Regression test: `test_asset_manager.cpp`'s
`asset_manager_fixture.ConcurrentLoadAndFieldWriteOnMaterialAssetDoesNotRace`.

**Not yet audited / follow-up:** `atlas_asset`, `font_asset`, `sound_asset`,
`video_asset` store their decoded content in plain C++ members (not bison
fields) populated by their own `load_contents()`, and their own accessors
(`atlas_asset::page_size()`/`page_count()`/`find_image()`/etc.) don't yet go
through `asset::read_lock()`. A ThreadSanitizer run of
`genie_assets_tests` still shows a race in `atlas_asset`'s `images_` map
(`std::_Hash_node<..., atlas_image_entry>`) — same class of bug, not yet
fixed. Any code that calls `asset_manager::load()` for one of these types and
immediately reads the returned asset's fields/members (mirroring the
`material_asset` pattern above) is exposed. Wiring `read_lock()`/
`write_lock()` into their own accessors (following the `shader_asset`
pattern) is the natural next step.

#### 3. (Follow-up audit, real, fixed) Two more places aliased a class-level
   `dynamic_ptr` the same way `findField()` did

A follow-up audit of `bison` for other "instance shares state that should be
independent" bugs of the same shape as #1 turned up two more real instances,
both in `extern/bison/src/bison/bison_object.hpp`:

- **`dynamic`'s copy constructor** did a shallow `fields_(that.fields_)` map
  copy, so a `dynamic_ptr`-valued field aliased the original's nested object
  instead of getting an independent copy — the same hazard as #1, but via
  direct object copy-construction rather than prototype inheritance.
  Genuinely reachable via `bison_handle_to_dynamic()`
  (`extern/bison/src/rmi/rmi_c.cpp`), which every C-ABI binding (C#, Python
  via ctypes, etc.) goes through to convert a caller-owned `bison_handle`
  into a `dynamic` for an RMI call's `params`/`fields`/`projection`
  argument — the caller keeps the original handle and is free to keep
  mutating it after the call. **Fix:** the copy constructor now clones
  `dynamic_ptr` fields via `clone_ptr()`, matching the class's own
  `clone()`/`clone_into()` contract. Regression test: `bison_tests.cpp`'s
  `DynamicTests.CopyConstructorClonesDynamicPtrField`.

- **`findMethod()`'s inheritance cache** — the literal method-caching analog
  of #1's `findField()` bug: the "slow path" caches an inherited `method`
  into the instance's own `methods_` map, and a `method`'s `input_`/`output_`
  parameter specs are `dynamic_ptr`, so a naive copy aliased the class
  prototype's spec objects across every instance. Currently latent rather
  than exploited (only the const `inputSpec()`/`outputSpec()` accessors are
  used anywhere in bison/wish/genie today, so nothing mutates the aliased
  spec in practice), but it is exactly the "other method that caches the
  class value" pattern and would silently reintroduce #1's bug class the
  moment any caller obtains a mutable reference to a method's spec. **Fix:**
  `findMethod()` now clones `input_`/`output_` the same way `findField()`
  clones an inherited `dynamic_ptr` field. Regression test: `bison_tests.cpp`'s
  `InheritanceTest.InheritedMethodSpecIsClonedPerInstance`.

Vector-typed fields (`std::vector<bool/int32_t/float/uint8_t>`, the other
shape the audit specifically checked) were ruled out: unlike `dynamic_ptr`,
`std::vector` deep-copies by value under `field`'s default copy semantics, so
there is no aliasing mechanism there.

### How to reproduce / verify

Build with ThreadSanitizer instead of (or alongside) the automation-module
repro this section used to document — it is far more direct for this class
of bug and does not require driving the UI at all:

```sh
cmake -S . -B build -DWISH_ENABLE_AUTOMATION=ON -DWISH_ENABLE_WEB=ON \
    -DWISH_ENABLE_SDL3=ON -DGENIE_ENABLE_SDL3_GPU=OFF -DGENIE_ENABLE_SDL3_GL=OFF \
    -DGENIE_ENABLE_WEB_DEFERRED=ON -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_CXX_FLAGS="-fsanitize=thread -g -O1" -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=thread"
cmake --build build --target genie
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
  TSAN_OPTIONS="halt_on_error=0" ./build/app/genie --renderer web_deferred --web_port 8099
```

Before the fix, this crashed inside `ImGui::TableNextRow` within seconds of
startup, with no interaction needed (`build_dock_container()`'s dockspace
element and `hierarchy_window`'s `Table` both relying on the same shared
"children" default was enough on its own). After the fix, the same build
runs cleanly through startup and through a scripted burst of Hierarchy-window
row clicks (driving raw `INPUT`/`QUERY_TREE` WebSocket messages per
`src/automation/DESIGN.md` — Playwright/`AutomationClient` was unreliable
against this renderer's large per-frame payload in earlier attempts, as
previously noted here) with zero ThreadSanitizer warnings beyond one
pre-existing, unrelated race in `miniaudio`'s zero-silence buffer
(`extern/miniaudio/miniaudio.h`, audio device callback thread vs.
`audio_manager` construction — not investigated as part of this issue).

`genie_editor_hierarchy_window_tests` and `genie_assets_tests` both pass
(25 and 48 tests respectively) under the same ThreadSanitizer build.
