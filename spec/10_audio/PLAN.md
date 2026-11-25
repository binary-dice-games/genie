# 10_audio — Implementation Plan (Iteration 7: Audio)

See [DESIGN.md](DESIGN.md) for the audio design and
[../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md) for
the overall architecture. This plan continues the step numbering of
[../01_core_architecture/PLAN.md](../01_core_architecture/PLAN.md) (Steps
1-14, Iteration 1), so it starts at Step 15. Status tags:

`[PLANNED]` not started · `[WORKING]` in progress · `[DONE]` complete and
tested · `[BLOCKED]` waiting on an external decision or dependency.

---

## Step 15 — Vendor miniaudio `[DONE]`

**Goal:** genie can link and call into miniaudio, on the platforms wish
already builds on, with a smoke test proving a device-less engine can
actually decode and mix a real audio file.

**Deliverables:**
- `extern/miniaudio` — genie's own submodule (`mackron/miniaudio`); genie's
  first third-party dependency of its own, alongside `extern/wish`.
- Root `CMakeLists.txt`: `add_subdirectory(extern/miniaudio)` (upstream
  options forced off: examples/tests/tools/install) — miniaudio ships a real
  `CMakeLists.txt` (unlike `stb_image`), so this is the same integration
  shape as wish's `sdl3`/`civetweb`, not a hand-rolled `INTERFACE` target;
  it also picks up that build's own Linux `pthread`/`m`/`dl` linking for
  free.
- `src/CMakeLists.txt`: `target_link_libraries(genie_server PRIVATE
  miniaudio)`; `ole32`/`user32`/`winmm` linked under `if(WIN32)` (unverified
  against a real MSVC/MSYS2 build — DESIGN.md §13.7).

**Tests** (`src/audio/tests/test_miniaudio_smoke.cpp`, new `genie_audio_tests`
GoogleTest target): a `noDevice` engine (`ma_engine_config::noDevice =
MA_TRUE`, explicit channels/sample rate — no real audio hardware touched)
constructs/tears down repeatedly without error; loads a hand-built in-memory
sine-wave WAV via `ma_sound_init_from_file(..., MA_SOUND_FLAG_DECODE, ...)`,
mixes it via `ma_engine_read_pcm_frames()`, and confirms both non-silent
output and correct end-of-playback detection (`ma_sound_at_end()`/
`ma_sound_is_playing()`).

---

## Step 16 — `sound_asset` `[DONE]`

**Goal:** `sound_asset` exists as a registered `"genie"`-namespace bison
class descending from `asset`, following `texture_asset`'s two-phase-load
shape (DESIGN.md §13.2), with a background-thread-safe magic-bytes
validation step.

**Deliverables:**
- `src/assets/sound_asset.hpp/.cpp` — one field (`"path"`), manual
  `clone_ptr()` override, `load_contents()` checking WAV (`"RIFF"`/`"WAVE"`),
  FLAC (`"fLaC"`), and MP3 (`"ID3"` tag or a bare MPEG frame-sync byte
  pair) leading signatures — not a real decode (DESIGN.md §13.2's
  rationale). Deliberately no `is_music`/default-volume field.
- `register_sound_asset()` added to `register_engine_classes()`'s asset
  block, after `register_font_asset()`, before `register_asset_manager()`.

**Tests** (`src/audio/tests/test_audio_classes.cpp`): registration
idempotent; `"path"` field present and typed correctly; `clone_ptr()`
preserves concrete type; `load_contents()` returns `true` for valid
WAV/FLAC/ID3-tagged-MP3/bare-frame-sync-MP3 fixtures and `false` for
garbage/empty files.

---

## Step 17 — `audio_source` component `[DONE]`

**Goal:** `audio_source` exists as a registered component resolving a
`sound_asset` by name (DESIGN.md §13.3), with `play()`/`pause()`/`stop()`
RMI methods, holding zero engine state of its own.

**Deliverables:**
- `src/scene/audio_source.hpp/.cpp` — fields `sound_name`, `volume`, `loop`,
  `autoplay`, `attenuation_model`, `min_distance`/`max_distance`,
  `play_state`, `play_request_id`; `resolved_sound(asset_manager&)` mirrors
  `material_component::resolved_material()` line-for-line; `play()`/
  `pause()`/`stop()` registered as RMI methods mirroring
  `pose_component::set_position`'s `addMethod` shape. `play()` always bumps
  `play_request_id`, which is what lets `audio_manager` (Step 19)
  distinguish "restart an already-playing sound" from "leave it alone."
- `register_audio_source()` added to the component block of
  `register_engine_classes()`, after `register_text_component()`, before
  `register_object()`.

**Tests** (`test_audio_classes.cpp`): registration/defaults/clone;
`resolved_sound()` short-circuits on an empty name without calling
`asset_manager::find()`; two components with the same name share the
cached resolution; `set_sound_name()` invalidates the cache;
`play()`/`pause()`/`stop()` drive the expected `play_state`; repeated
`play()` calls keep bumping `play_request_id`.

---

## Step 18 — `audio_listener` component `[DONE]`

**Goal:** `audio_listener` exists (DESIGN.md §13.4), with a
`master_volume` field and a statically-testable forward-vector derivation.

**Deliverables:**
- `src/scene/audio_listener.hpp/.cpp` — one field (`master_volume`); a
  `static vec2 forward(const transform2d&)` helper applying the canonical
  local vector `{0, -1}` via `apply_vector()`, matching
  `light_component`'s directional-light derivation exactly, callable
  without a live scene for unit testing.
- `register_audio_listener()` added to the component block, after
  `register_audio_source()`.

**Tests** (`test_audio_classes.cpp`): registration/defaults/clone;
`forward()` at identity, 90°, and 180° rotations matches
`light_component`'s own `apply_vector({0,-1})` formula.

---

## Step 19 — `audio_manager` `[DONE]`

**Goal:** A per-session singleton owning one `ma_engine`, ticked once per
`Viewport` render, driving every `audio_source`/`audio_listener` in the
ticked scene plus an independent music/crossfade bus (DESIGN.md §13.5).

**Deliverables:**
- `src/audio/audio_manager.hpp/.cpp` — pimpl'd (`engine_impl` opaque,
  defined only in the `.cpp`, the sole translation unit including
  `<miniaudio.h>`); `instantiate(asset_manager_ptr, resource_dir)`;
  device-less degradation on `ma_engine_init()` failure; `tick(scene&)`
  implementing the full `{stopped,playing,paused} x
  {request-id-changed}` transition table, listener discovery/push,
  self-healing eviction of removed objects, and autoplay; `play_music()`/
  `crossfade_to()`/`stop_music()` RMI methods on the music bus. Every live
  `ma_sound` is constructed in place inside its final storage (a map node
  or a separately heap-allocated `unique_ptr`) — never in a temporary later
  moved in, since miniaudio wires a sound's own address into its engine
  node graph.
- `register_audio_manager()` registers `"__GenieAudioManager"` with
  `play_music`/`crossfade_to`/`stop_music` as RMI methods (mirroring
  `asset_manager::load`'s `addMethod` shape); no fields, no factory (same
  shape as `event_manager`).
- `src/CMakeLists.txt`: `audio/audio_manager.hpp/.cpp` added to
  `genie_server`.

**Tests** (`src/audio/tests/test_audio_manager.cpp`, all running against
whichever engine this environment actually opens — a real device or the
`noDevice` fallback, behaviorally identical either way): construction never
throws regardless of device availability; an autoplay, non-looping source
starts and self-stops (`play_state` writes back to `"stopped"`) once
finished; explicit `play()`/`pause()`/`stop()` drive the expected
create/pause-in-place/resume/tear-down sequence across ticks; removing an
object between ticks evicts its live sound with no explicit cleanup call;
`pose_component::set_position()` between two ticks changes what
`ma_sound_get_position()` reports; zero listeners doesn't crash; two
listeners is deterministic (first found wins); `play_music`/`stop_music`/
`crossfade_to` start/stop/crossfade the music bus correctly, including the
old track surviving until its fade-out duration elapses.

---

## Step 20 — `genie::context`/`genie::server`/`genie::standalone`/registry wiring `[DONE]`

**Goal:** `audio_manager` is reachable exactly like `asset_manager`/
`scene_manager`/`event_manager`/`editor_manager`, in both `genie::server`
and `genie::standalone` (DESIGN.md §13.6).

**Deliverables:**
- `src/server/genie_context.hpp`: `audio_manager_ptr audio_manager`.
- `genie_server.cpp`/`genie_standalone.cpp`'s `on_session_created()`:
  `gs.audio_manager = audio_manager::instantiate(gs.asset_manager,
  gs.resource_dir);` (after `gs.asset_manager` is assigned, since it's a
  constructor dependency).
- Both files' `on_create_object()`: new `"__GenieAudioManager"_key` branch.
- `register_audio_manager()` call added to `register_engine_classes()`'s
  manager block.

**Tests** (`src/server/tests/test_genie_context.cpp`, extending the
existing suite): `audio_manager` non-null immediately after
`on_session_created`; two sessions get distinct instances; `play_music`/
`stop_music` are reachable end-to-end over a real RMI client connection
without throwing.

---

## Step 21 — Integration: `render_viewport` actually drives audio `[DONE]`

**Goal:** Beyond Step 19's direct-`tick()` tests, prove the real call site
added to `render_viewport_forward()`/`render_viewport_deferred()`
(`src/imgui/genie_ui_renderer.cpp`) — right alongside
`render_text_overlay()`/`draw_and_handle_gizmo()`, per §1's render-mode-
parity policy — actually runs during a real `render_viewport()` call.

**Deliverables:**
- `render_viewport_forward()`/`render_viewport_deferred()`: `if
  (gs.audio_manager) gs.audio_manager->tick(*sc);` added right before each
  function's own `render_text_overlay()` call.
- `audio_manager::debug_source_position(key_t)`: a small test-only
  introspection hook (mirroring `asset_manager::debug_decode_count()`'s
  precedent) returning `ma_sound_get_position()`'s result for a tracked id,
  added specifically so this integration test can observe engine-side state
  without needing any miniaudio type in `audio_manager.hpp`.

**Tests** (`src/imgui/tests/test_genie_ui_renderer.cpp`, extending the
existing `memory_server_transport`/`tracking_server` fixture): a new
`build_audio_test_scene()` helper (mirroring `build_test_scene()`'s
save/load-through-`scene_manager` convention) builds a scene with one
`audio_listener` object and one looping, autoplaying `audio_source` object;
two consecutive `render_viewport()` calls, with the source object's
position changed via `pose_component::set_position()` between them, show
two different engine-reported positions — proving the wiring from Step 20
through the actual render call site, not just `audio_manager::tick()`
exercised directly.

---

## Completion Criteria (Iteration 7 — Audio)

Iteration 7 is complete when:
1. `cmake -S . -B build && cmake --build build` succeeds with the new
   `extern/miniaudio` submodule vendored.
2. `ctest --test-dir build` passes, including `genie_audio_tests`, the
   extended `genie_context_tests`, and the extended
   `genie_ui_renderer_tests`.
3. `audio_manager` spatializes an `audio_source` relative to an
   `audio_listener` (position/panning updates each frame, Step 21) and
   correctly crossfades between two music tracks (Step 19).
4. DESIGN.md §13, README.md's Status section, and this file are all updated
   to reflect the shipped design, not a stale draft of it.
5. Every step above is tagged `[DONE]`.

