# 23_scripting — implementation plan

Implements [DESIGN.md](DESIGN.md): sandboxed PocketPy scripts as assets,
attached through `ScriptComponent`, driven by `script_manager`, reaching
the engine through bison reflection. Section references ("DESIGN 7.2")
point into that document. Follow the steps in order. Update this plan
before diverging from it, and tag each step with its result when done
(`[done]`, `[done, deviated: ...]`).

Every step keeps the native build, the `wasm` preset and all existing tests
green. Every step that adds C++ also adds GoogleTest coverage in
`genie_scripting_tests`.

## Step 1: Vendor PocketPy and build it everywhere [done, deviated: pinned v2.2.0; genie-owned CMake target; audit in DESIGN 5.1; native and wasm (Emscripten) builds]

**Goal:** a PocketPy VM can be created, run a string and be destroyed,
natively and in the wasm build.

**Deliverables:**
- `extern/pocketpy` submodule pinned to a v2.2.x release tag. A
  `genie_pocketpy` static target compiles the amalgamated `pocketpy.c`
  with `PK_ENABLE_OS=0`, `PK_ENABLE_DLL=0`, `PK_ENABLE_THREADS=0` and
  `PK_ENABLE_WATCHDOG=1` (DESIGN 5.1). The MSVC `/utf-8`
  `/experimental:c11atomics` flags are set.
- `GENIE_ENABLE_SCRIPTING` CMake option (default `ON`, also in the `wasm`
  preset). `docs/building.md` gains a row for it.
- `src/scripting/script_vm.hpp/.cpp` + `script_vm_pocketpy.cpp`:
  create/destroy (one VM index), `exec(source, filename)`, and a
  `call_with_deadline` skeleton.
- An audit note appended to DESIGN 5.1 recording exactly what
  `PK_ENABLE_OS=0` removes, and the full list of built-ins and modules a
  fresh VM exposes.

**Tests:** `ScriptVm.ExecReturnsValue`, `ScriptVm.TwoVmsAreIsolated`
(a global set in VM A is invisible in VM B), run natively and under the
wasm Node test runner.

## Step 2: The sandbox [done, deviated: allocator via PK_MALLOC override, watchdog clock redirect and trace re-arm (DESIGN 5.1/5.5); scrub empties modules (5.2); fuzz target not added]

**Goal:** layers 2, 3 and 5 of DESIGN section 5. Escapes fail and limits
hold before any engine object is reachable.

**Deliverables:**
- VM scrub: built-in and module allowlists (DESIGN 5.2), applied in
  `script_vm::create()`.
- `lazyimport`/`importfile` hooks that resolve only allowlisted native
  modules and script assets through an injected resolver (DESIGN 5.3). The
  resolver is stubbed with an in-memory map until step 4.
- Watchdog around every VM entry with the per-callback and per-frame
  budgets. Per-VM heap accounting through `py_appcallbacks()` allocator
  hooks with the soft cap (DESIGN 5.5). `scripting.*` keys are read via
  `genie::config`.
- `src/scripting/tests/sandbox/*.py` escape probes plus the checked-in
  surface snapshot (`sandbox_surface.txt`).
- An opt-in libFuzzer target for `script_vm::exec` (`GENIE_ENABLE_FUZZ`).

**Tests:** `Sandbox.*`: each probe in DESIGN 13 fails as expected;
`Sandbox.InfiniteLoopTimesOut`; `Sandbox.RecursionStops`;
`Sandbox.HeapCapStopsScripts`; `Sandbox.SurfaceMatchesSnapshot`. All of
them also run as wasm.

## Step 3: The bison bridge [done, deviated: id-based object refs, ScriptArgs instead of input specs, no identity cache (DESIGN 15); bridge covered by ScriptManagerTest.*]

**Goal:** any scriptable bison object can be read, written and called from
Python with no per-class binding code (DESIGN section 7).

**Deliverables:**
- `src/scripting/script_attributes.hpp`: `Scriptable`, `ScriptHidden`,
  `ScriptReadOnly`, `ScriptSetter`, `ScriptAlias` (bison attributes,
  styled after `ShaderParam`).
- `src/scripting/script_bridge.hpp` + `script_bridge_pocketpy.cpp`: the
  `genie.Ref` type over `weak_ptr<dynamic>`, the identity cache,
  `getattribute`/`setattribute`/`dir` hooks, value conversion (DESIGN 7.3),
  method calls with keyword/positional mapping and result unwrapping
  (DESIGN 7.5), and exception translation.
- Attributes applied: `Scriptable` on `Object`, `Component`, `Scene` and
  `Layer`; `ScriptSetter` on `pose_component` position/rotation/scale and
  on the name-setting setters; `ScriptAlias` on every component class;
  input specs on the common setters (`set_position`, `set_rotation`,
  `set_scale`, rigidbody velocity/impulse).
- A registration audit: every scriptable field or method is registered with
  `_rkey`, so that `dir()` works.

**Tests:** `ScriptBridge.*`: a round trip per field type;
`PoseWriteDirtiesQuadTree`; `HiddenMemberIsInvisible`;
`ManagerMemberDeniedByDefault`; `DeadRefRaises`; `RefIdentityIsStable`;
`PositionalCallUsesInputSpec`; `CppExceptionBecomesRuntimeError`.

## Step 4: `script_asset` and the `"script"` toolchain [done]

**Goal:** scripts are assets (DESIGN 6.1).

**Deliverables:**
- `src/assets/script_asset.hpp/.cpp` (`"ScriptAsset"`): source,
  `language`, size and UTF-8 checks, a `revision` counter on reload.
  Registered in `register_engine_classes()`.
- The step 2 import resolver is switched to `asset_manager`, under
  sandboxed paths.
- A `"script"` toolchain in `src/toolchains/` that copies
  `assets/**/*.py` and syntax-checks each file with a native VM. Its
  default `.meta` is documented in `spec/13_asset_toolchains/DESIGN.md`.
- An update to `spec/03_assets/DESIGN.md`'s "Concrete asset classes".

**Tests:** `ScriptAsset.LoadsSource`, `RejectsOversize`,
`RejectsInvalidUtf8`, `ImportResolvesSiblingScript`,
`ImportOutsideSandboxFails`; toolchain test `ScriptToolchain.SyntaxErrorFailsBake`.

## Step 5: `ScriptComponent`, `script_manager` and lifecycle [done, deviated: no slot_count field]

**Goal:** a script attached to an object runs `on_create`/`on_enable`/
`on_start`/`on_tick`/`on_late_tick`/`on_disable`/`on_destroy` in play mode
(DESIGN 6.2, 6.3, 8.1, 8.2, 8.4).

**Deliverables:**
- `src/scene/script_component.hpp/.cpp` with slots and its bison methods.
- `src/scripting/script_manager.hpp/.cpp` (`"__GenieScriptManager"`):
  wired into `genie::context`, `attach_managers()`, `find_manager()`,
  session VM index allocation, instance reconcile, params schema +
  overlay, fault isolation, `status()`, `debug_step()`.
- The embedded `genie` Python layer: `Behaviour`, `genie.time`, `print` →
  log (`resources/embedded/scripting/genie/`).
- `update_session()` calls `tick()`/`late_tick()` at the DESIGN 8.2
  positions, gated by play mode, with `reset_clock()` like the other
  ticked managers.
- An update to `spec/05_server/DESIGN.md`'s manager list and to
  `spec/01_core_architecture/DESIGN.md`'s `genie::context` list.

**Tests:** `ScriptManager.LifecycleOrder`,
`StartRunsBeforeFirstTickForSameFrameSpawns`, `ParamsOverlayDefaults`,
`ExceptionFaultsOnlyThatSlot`, `DisabledSlotGetsNoTick`,
`DestroyedObjectGetsOnDestroy`, `PlayStopDropsInstances`,
`NotTickedInEditMode`, and `RmiCallIsQueuedToTick` (calls from a non-render
thread never enter the VM).

## Step 6: Event routing [done, deviated: messages positional (DESIGN 9.5)]

**Goal:** engine events reach scripts (DESIGN 8.6).

**Deliverables:**
- `script_routes.cpp`: the routing table for trigger, collision,
  animation, particle and input channels. Routes are bound per class only
  when the callback exists.
- `genie.send` / `on_message`, `genie.publish` / `self.subscribe` with
  limits (DESIGN 9.5, 5.5).

**Tests:** `ScriptEvents.TriggerEnterExitOncePerSide` (a body moved through
a trigger with physics `debug_step`), `CollisionReachesBothObjects`,
`AnimationEndRoutes`, `AllSlotsReceiveInOrder`, `SendIsQueuedNotReentrant`,
`ClassWithoutCallbackIsNotSubscribed`, `SubscriptionsDieWithInstance`.

## Step 7: Generator coroutines [done; PausedClockDoesNotJump not added: generators reuse coroutine_manager's clock reset]

**Goal:** `self.start(gen)` with `yield genie.next_frame()` /
`wait_frames` / `wait_seconds` / `wait_until` / nested generators, run by
`coroutine_manager` (DESIGN 8.3).

**Deliverables:** the `drive_generator` adapter, the yield objects in the
`genie` layer, stop handles, per-instance limits, and a watchdog on every
step and predicate.

**Tests:** `ScriptCoroutine.*`: each yield type with deterministic
`debug_step`, `NestedGeneratorComposes`, `StopsWithInstance`,
`RaisingGeneratorFaultsSlot`, and `PausedClockDoesNotJump` (play-mode
pause).

## Step 8: The `genie` API surface [done, deviated: spawn takes components inline, plus clone(); storage JSON in one file]

**Goal:** scripts can control the game state (DESIGN 9.1-9.3).

**Deliverables:**
- `genie.scene` (`find`, `find_by_tag`, `objects_with`, deferred `spawn`
  from templates, deferred `destroy`, deferred `load`/`load_additive`).
  Objects gain a `tags` string-array field if none exists, which is noted
  in `spec/04_scene_graph/DESIGN.md`.
- `genie.audio`, `genie.input`, `genie.nav`, `genie.assets` and
  `genie.physics` as reflected manager refs, with `Scriptable` applied
  member by member to the methods listed in DESIGN 9.2. Each subsystem's
  `DESIGN.md` notes which of its members are scriptable.
- `genie.random` on `seeded_rng`, `genie.math` helpers, and
  `genie.storage` with its size cap.

**Tests:** one test per facade, each driving a real manager through
`debug_step` (e.g. `ScriptApi.LoadSceneIsDeferredToFrameEnd`,
`SpawnFromTemplate`, `PlayMusicReachesAudioManager`,
`StorageRoundTripsAndCaps`, `StoragePathIsNotScriptVisible`).

## Step 9: Pointer events [done; verified in the real app (web_deferred, --game) by clicking; no automated SDL3 automation test]

**Goal:** `on_click` / `on_pointer_enter` / `on_pointer_exit` (DESIGN 8.6).

**Deliverables:** `pointer_*` channel publishing from the Game view and
from the play-mode Scene view, reusing the editor's alpha-aware picker and
limited to objects with pointer callbacks. Routes are added to the table.

**Tests:** `ScriptPointer.ClickHitsTopmostClickable`,
`TransparentPixelFallsThrough`, `HoverEnterExitPairs`, plus one SDL3
native automation test that clicks an object and asserts a script-driven
text change.

## Step 10: Network gate [done for the gate and GET; POST raises NotImplementedError; AllowedHostCompletesNextFrame not added (no local test server)]

**Goal:** `genie.net` exists with the allowlist gate (DESIGN 9.4).

**Deliverables:** asynchronous `get`/`post` over wish's `net::http_get`
natively and `emscripten_fetch` in wasm, with
`scripting.net.allowed_hosts` (empty by default).

**Tests:** `ScriptNet.DeniedByDefault`, `AllowedHostCompletesNextFrame`
(against a local test server, native only), and `CallbackFaultIsolated`.

## Step 11: Editor integration and hot reload [partly done: Inspector slots/params/errors, Assets .py tiles, hot reload. Not done: Create > Script template, Script editor panel, MCP script tools, profiling pass]

**Goal:** authoring scripts in the editor (DESIGN 8.5, 11).

**Deliverables:**
- Inspector slot sections with schema-driven params and inline faults.
  `set_param`/`add_slot`/`remove_slot` editor commands (undoable).
- Assets panel `.py` tiles and icon, drag-to-attach, "Create > Script"
  template.
- Log panel `path:line` entries.
- Hot reload with attribute carry-over.
- A Script editor panel on `imgui_color_text_edit` (may be split into its
  own step if large).
- MCP: script status in the editor state resource, documented in
  `docs/mcp.md`.
- Profiling pass over the reflection hot path (DESIGN 14), with
  optimizations only where measured.

**Tests:** editor command tests for slot add, remove and param edit with
undo/redo; `HotReload.KeepsMatchingAttributes`;
`HotReload.CompileErrorKeepsOldModule`; an automation test that drags a
script tile onto an object and sees a new slot in the Inspector tree.

## Step 12: Demo, docs and wasm end to end [done, deviated: demo is spinner/bobber/clicker/status instead of door/movement/coin; verified by hand-driven screenshots (native web_deferred --game incl. clicks; wasm genie.html?game=true in headless Chromium, frame counter and motion advancing, no page errors) rather than committed automation tests; genie_scripting_tests pass as wasm under Node]

**Goal:** the feature is usable and documented.

**Deliverables:**
- Demo scripts in `assets/scripts/demo/` (door trigger, player movement
  from input, coin pickup with sound and despawn) wired into
  `app/demo_client.cpp`'s demo scene.
- `docs/scripting.md`: a script author guide covering the supported
  PocketPy dialect, the callback list, the `genie` API reference and the
  sandbox rules. It gets a row in README's "Further Documentation".
- A README "Iteration" paragraph and an update to this project's
  `spec/INDEX.md` row.
- A wasm end-to-end run of the demo in headless Chromium.

**Tests:** native SDL3 automation and wasm screenshot tests of the demo
interactions (door opens, coin disappears).

## Completion Criteria

- A `.py` asset attached via `ScriptComponent` receives every callback in
  DESIGN 2/8.6 and changes game state only through reflected bison members
  and the `genie` API, in both the native and the wasm builds.
- Every sandbox probe fails, the surface snapshot matches, and the
  watchdog, recursion and heap limits fault only the offending slot (or
  session, for the heap cap) without crashing the engine.
- No engine class has hand-written Python binding code. Exposure is
  driven entirely by the `Scriptable` attribute family.
- All scripting state a client needs is reachable as bison fields and
  methods (RMI, C ABI, MCP).
- `genie_scripting_tests` pass natively and as wasm. The existing suites
  are unchanged and green.
- `spec/INDEX.md`, README, `docs/scripting.md` and the touched subsystem
  `DESIGN.md`s are updated.
