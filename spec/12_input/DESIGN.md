# 12_input — device input resolution (`src/input`)

See [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md) for the overall architecture.

genie's input system resolves raw device state (keyboard, mouse, gamepad,
touch, accelerometer) into named, semantic **actions** — modeled on
Unity's Input System (Action Maps → Actions → Bindings), plus a
**gesture** action kind that recognizes tap/long_press/pan/swipe/pinch/
rotate from multitouch. Raw device state is read via SDL3's global-query
APIs (`SDL_GetKeyboardState()`, `SDL_GetMouseState()`, `SDL_GetGamepad*()`,
`SDL_GetTouchFingers()`, `SDL_GetSensorData()`); no new vendored
dependency, since SDL3 is already a `genie_core` dependency (transitively
via `wish_server`, directly via `sdl3_gpu_renderer`).

**Keyboard/mouse/gamepad are scoped to `sdl3`/`sdl3_gpu`** — under
`--renderer web_deferred` there is no SDL events subsystem receiving real
input (no window exists to receive it), so those controls sample as
false/zero (a safe no-op, not a crash). **Touch, gesture, and
accelerometer work under both backends**: `web_deferred_renderer`
(`src/render/`) decodes browser-reported touch/`devicemotion` samples from
the wire protocol (`wish::draw_protocol`'s `touch_down`/`touch_move`/
`touch_up`/`touch_cancel`/`motion` message kinds) and exposes them via the
`genie::web_input_source` interface; `genie_ui_renderer.cpp`'s
`input_manager->tick()` call sites bridge them in via
`input_manager::ingest_web_touch_samples()`/`ingest_web_motion_sample()`
before every tick, the same way `sdl3_gpu` samples SDL3's touch/sensor
APIs directly. Either source ends up in the same bindable controls and
gesture recognizer — `resolve_action()` and the recognizer never know
which source a given tick's samples came from.

## Data model (`input_action_map.hpp/.cpp`)

Three `bison::dynamic` classes registered in the `"genie"` namespace,
deliberately bundled in one file pair rather than one class per file (unlike
scene-graph entities, none of these three is ever addressed independently
outside a config asset):

- **`input_binding`** (`"InputBinding"`) — one device control feeding an
  action: `"device"` (`key_t`, default `"keyboard"_key`:
  `"keyboard"`/`"mouse"`/`"gamepad"`/`"touch"`/`"accelerometer"`/
  `"gesture"`), `"control"` (`key_t`, e.g. `"w"_key`, `"space"_key`,
  `"mouse_left"_key`, `"left_stick_x"_key`, `"button_south"_key`,
  `"touch0_x"_key`, `"accel_x"_key`, or (for the `"gesture"` device only) a
  gesture type like `"pinch"_key` — validated against `input_controls.hpp`'s
  canonical per-device name tables, resolved to real SDL scancode/button/
  axis/finger/sensor values only inside `input_manager.cpp`'s pimpl'd
  backend), `"axis_role"` (`key_t`, default `"none"_key`: `"none"` for a
  Button or a whole analog axis passed straight through, `"positive"`/
  `"negative"` for an Axis1D composite half, `"positive_x"`/`"negative_x"`/
  `"positive_y"`/`"negative_y"` for an Axis2D 4-way composite half, e.g.
  WASD, or `"x"`/`"y"` for a whole analog axis feeding one Axis2D
  component, e.g. a gamepad stick or a touch slot's position), `"scale"`
  (`float`, default `1.0f`).
- **`input_action`** (`"InputAction"`) — a named, semantic action:
  `"name"` (`std::string`), `"kind"` (`key_t`, default `"button"_key`:
  `"button"`/`"axis1d"`/`"axis2d"`/`"gesture"` — see "Gestures" below for
  the last), `"bindings"` (`dynamic_ptr` named collection of
  `input_binding`, via `add_binding()`), `"channels"` (`dynamic_ptr`
  index-keyed collection of plain `key_t` values, mirroring `scene`'s
  `"__layers_order__"` cache pattern of storing bare `key_t`s at numeric
  indices, via `add_channel()` — the `event_manager` channels this
  action's resolved-state changes are sent to), `"deadzone"` (`float`,
  default `0.15f`, axis kinds only; unused for `"gesture"`).
- **`input_action_map`** (`"InputActionMap"`) — a named group of actions
  enabled/disabled as a unit: `"name"` (`std::string`), `"actions"`
  (`dynamic_ptr` named collection of `input_action`, keyed by the action's
  own name, via `add_action()`).

Every collection field reuses the generic `bdg::genie::set_collection_entry()`/
`remove_collection_entry()` helpers (`spec/04_scene_graph/DESIGN.md`'s "Named-collection
mutation pitfall" applies here too — always replace the field wholesale, never
fetch-and-mutate in place). Nothing tracks or limits reuse: the same control
name may appear in bindings across as many actions/maps as needed, and one
action can fan out to many channels via its `"channels"` collection.

## Multitouch, accelerometer, and gestures

Two new device families slot into the existing binding model with **no new
fields** — `resolve_action()`'s button/axis1d/axis2d branches are unchanged;
touch/accelerometer controls are just more entries in the same
control-name → sampled-value maps mouse/gamepad already populate:

- **`"touch"`** — up to `input_controls::kMaxTouchSlots` (4) simultaneous
  fingers, each a stable `touch0`.."touch3" slot: `"touchN_down"` (digital),
  `"touchN_x"`/`"touchN_y"` (analog, normalized `[0, 1]`, matching SDL3's
  own `SDL_Finger` convention — *not* `mouse_x`/`mouse_y`'s raw-pixel
  convention, since normalized coordinates need no window/canvas size on
  either sampling path). A slot's OS/browser touch id is assigned on first
  contact and released the tick that id disappears (`input_manager.cpp`'s
  `apply_touch_points()`), so a binding to e.g. `"touch0_x"` tracks one
  finger for its whole lifetime regardless of the real touch id's own
  (large, unstable) value.
- **`"accelerometer"`** — `"accel_x"`/`"accel_y"`/`"accel_z"` (analog,
  meters/second², matching SDL3's `SDL_SENSOR_ACCEL` and the browser's
  `DeviceMotionEvent.acceleration` convention).

**Gestures are a third action `"kind"`: `"gesture"`.** A gesture action has
exactly one binding: `device: "gesture"`, `control` naming one of the
recognized gesture types (`"tap"`, `"long_press"`, `"pan"`, `"swipe"`,
`"pinch"`, `"rotate"`) — reusing `input_binding`/`input_action` completely
unchanged. `resolve_action()`'s one new `kind == "gesture"` branch reads
`gesture_recognizer::state(gesture_type)` for whichever type the action's
binding names, instead of sampling `digital`/`analog` directly.

### `input_gesture_recognizer.hpp/.cpp`

A stateful, SDL/web-free recognizer (`bdg::genie::gesture_recognizer`,
same isolation principle as `input_controls.hpp`) consuming a per-tick list
of active `touch_point{id, x, y}` (any source, up to 4) plus an explicit
timestamp, producing each gesture type's current `gesture_result`
(`changed`, `phase`, and whichever payload fields that type documents —
mirrors `resolved_state`'s own "one struct, kind-dependent fields"
convention). `input_manager::impl` owns one instance, `update()`d once per
`tick()`/`debug_tick()` — never per-action, since several actions could
bind the same gesture type.

**Single-finger** (tap, long_press, swipe, pan) vs. **two-finger**
(pinch, rotate) recognition run independently: a second finger arriving
aborts whatever single-finger candidate was in progress (canceling an
in-progress pan; a not-yet-resolved tap/swipe/long_press candidate is
simply dropped, never synthesized). **Pan and tap/swipe are not mutually
exclusive** — pan is real-time drag feedback (fires continuously past a
1%-of-screen movement threshold); tap/swipe are a separate judgment made
only at release, from the gesture's total displacement and duration
(mirrors Android's `GestureDetector` firing both `onScroll` and `onFling`
from the same drag). Pinch/rotate report both a value cumulative since the
two-finger `"started"` tick (`scale`, `rotation`) and a this-tick delta
(`delta_scale`, `delta_rotation`), for callers that want to apply a
per-frame multiplicative zoom/rotation without recomputing from the
cumulative value.

Fixed v1 thresholds (not user-configurable, unlike `deadzone`): tap ≤300ms
& <2% movement; long_press ≥500ms stationary; swipe ≤500ms & ≥15%
distance; pan engages past a 1% drag threshold. Normalized-`[0, 1]`
distances make these resolution/DPI-independent but not
aspect-ratio-aware — an accepted v1 simplification, same spirit as
Axis2D's own undocumented diagonal-normalization gap (see "Known
limitations" below).

**Emission payload** (in addition to `"action"`/`"phase"`, same as every
other kind): `"gesture"` (`key_t`, which type fired — useful when several
gesture-bound actions share a channel), `"x"`/`"y"` (tap, long_press),
`"delta_x"`/`"delta_y"`/`"value_x"`/`"value_y"` (pan: this-tick delta,
cumulative since start), `"direction"`/`"speed"` (swipe), `"scale"`/
`"delta_scale"` (pinch), `"rotation"`/`"delta_rotation"` (rotate, radians).
Every field is always present, mirroring `wish::web_input_event`'s own
"flat, not a tagged union" convention — only the ones documented for the
actual bound gesture type are meaningful.

## Config format and loading (`input_config.hpp/.cpp`)

Both JSON and YAML are supported, dispatched by file extension (`.json` vs
`.yaml`/`.yml`) via `bison::extensions::from_json()`/`from_yaml()`. JSON is
the canonical/documented format (mirrors Unity's own `.inputactions` JSON);
YAML is there for hand-editing convenience.

Root shape: `{"action_maps": [ {"name": ..., "actions": [...]}, ... ]}`, each
action `{"name": ..., "kind": ..., "bindings": [...], "channels": [...],
"deadzone": ...}`, each binding `{"device": ..., "control": ...,
"axis_role": ..., "scale": ...}`. Parsing (`parse_action_map()`/
`parse_action_maps_json()`/`parse_action_maps_yaml()`) is pure — no file I/O,
no SDL — and validates every field with explicit `findField<T>()`/
`get_as<T>()` checks, throwing a descriptive `std::runtime_error` naming the
offending map/action/binding and field on any structural problem or
unrecognized `"kind"`/`"device"`/`"control"`/`"axis_role"` value (validated
against `input_controls.hpp`'s canonical tables) — mirrors `scene::load()`'s
error style. `input_manager::load_action_maps(path)` is the thin I/O wrapper:
resolves @p path against the session's `resource_dir` the same way
`asset_manager`/`scene` do (`wish::file_service::resolve_path`, sandboxed),
reads the file text, dispatches to the JSON/YAML parser by extension, and
`add_action_map()`s every parsed map.

`input_controls.hpp/.cpp` is a small, deliberately SDL-free file holding the
canonical device/control/axis-role/kind name tables as plain string sets,
shared by `input_config.cpp` (parse-time validation) and `input_manager.cpp`
(runtime SDL mapping) — a single source of truth guaranteeing nothing config
validation accepts is left unmapped by the SDL backend.

## `input_manager` (`input_manager.hpp/.cpp`)

Per-session singleton (mirrors `asset_manager`/`scene_manager`/
`event_manager`/`editor_manager`/`audio_manager`/`physics_manager`),
registered `"__GenieInputManager"`, reachable as `genie::context::input_manager`.
Constructed via `input_manager::instantiate(event_manager_ptr, resource_dir)`
— the same sibling-manager-dependency shape `audio_manager`/`physics_manager`
use. **Pimpl**, same discipline as audio/physics: `impl` is opaque,
forward-declared in the header, defined only in `input_manager.cpp`, the sole
translation unit that includes `<SDL3/SDL.h>` for keyboard/mouse/gamepad
state — an isolation choice, not a new dependency (SDL3 is already public
through `wish_server`).

Any number of action maps may be loaded (`load_action_maps()`/
`add_action_map()`); any subset may be **enabled concurrently**
(`enable_action_map()`/`disable_action_map()`/`is_action_map_enabled()`) —
e.g. a "Player" map and a "Menu" map both enabled at once. Nothing enforces
exclusivity or even action-name uniqueness across maps: a polling query for a
name present in more than one enabled map resolves to whichever enabled map
is visited first, an accepted ambiguity (mirrors Unity's own willingness to
reuse action names across maps). Alongside the event-driven path (below), a
direct polling API (`action_pressed()`/`action_value()`/`action_value2d()`)
reads each action's most-recently-resolved state without needing a
subscription — useful for per-frame gameplay code that doesn't want to
round-trip through `event_manager` every tick.

`add_action_map()`/`enable_action_map()`/`disable_action_map()`/
`is_action_map_enabled()`/`action_pressed()`/`action_value()`/
`action_value2d()` are each also exposed as bison methods (spec/18_architecture_migration/PLAN.md
step 7's public-API-surface audit); `action_value2d()`'s `vec2` result comes
back as `"x"`/`"y"` fields. **`"gesture"`-kind actions have no polling
equivalent** — a gesture is a momentary or continuously-changing recognizer
event, not a value that stays meaningfully "current" between ticks the way
a button/axis does, so gesture results are reachable only through the
event-driven path (`"channels"`), never `action_pressed()`/`action_value()`/
`action_value2d()`.

`ingest_web_touch_samples()`/`ingest_web_motion_sample()` are plain C++
methods, not bison methods -- they're renderer-internal plumbing
(`genie_ui_renderer.cpp`'s bridge calls them directly on the
`input_manager_ptr` it already holds), not part of the app-facing action
API `load_action_maps()` and friends expose.

## Runtime resolution algorithm

**Sampling** (`tick()` only, never `debug_tick()`, below): `SDL_GetKeyboardState()`,
`SDL_GetMouseState()`, `SDL_GetGamepads()`/`SDL_GetGamepadButton()`/
`SDL_GetGamepadAxis()`, `SDL_GetTouchDevices()`/`SDL_GetTouchFingers()`,
`SDL_GetSensorData()` — SDL3's *global-query* APIs, not push-based
`SDL_Event` forwarding, for every device family including touch/sensor.
This needs no renderer-level plumbing change: `sdl3_gpu_renderer::poll_events()`
already calls `SDL_PollEvent()` in a loop once per frame, which pumps the
queue these global-query functions read from — `input_manager` simply reads
state that already exists by the time it ticks. Only the **first connected
gamepad** and the **first `SDL_SENSOR_ACCEL` device** are sampled (no
per-device `source_id`/local-multiplayer scoping, see "Known limitations"
below).

**Web ingestion runs after SDL sampling, every real `tick()`, regardless of
`sdl_available`.** `sample_real_sdl()` clears `digital`/`analog` and
repopulates them from SDL (a no-op under `web_deferred`, where no window
ever receives real input), then unconditionally applies whatever
`ingest_web_touch_samples()`/`ingest_web_motion_sample()` most recently
staged into `impl`'s own persistent `web_active_touches`/
`pending_web_motion` state — applying this *after* the clear (not writing
into `digital`/`analog` directly from the ingest methods themselves) is
what keeps a web-ingested touch from being wiped out by the very next
tick's clear-and-resample. Touch samples from either source funnel through
the same `apply_touch_points()` helper (slot assignment +
`touchN_down`/`x`/`y` control writes + stashing the raw list for
`gesture_recognizer::update()`), so resolution never needs to know which
source populated them.

**Resolution**, once per `tick()`/`debug_tick()`, over every enabled map's
every action:
- **Button**: `true` if any bound control is digitally active, or (for a
  button bound to an analog control, e.g. a trigger) its analog value is
  `≥ 0.5`. Edge-detected against the action's last resolved state; emits only
  on change (`"phase"`: `"started"`/`"canceled"`).
- **Axis1D**: sums each binding's contribution (`±1 × scale` for a digital
  `"positive"`/`"negative"` role while held, raw sampled value `× scale` for
  an analog `"none"`-role control), clamps to `[-1,1]`, zeroes below
  `"deadzone"`.
- **Axis2D**: the same per-axis summation, independently for `x`
  (`"positive_x"`/`"negative_x"`/`"x"` roles) and `y`
  (`"positive_y"`/`"negative_y"`/`"y"` roles), each clamped to `[-1,1]`;
  `"deadzone"` applied to the resulting vector's *length* (matches Unity's
  2D-composite deadzone behavior), not per axis. **No diagonal-magnitude
  normalization** — a WASD diagonal press resolves to `(±1,±1)`, length
  `≈1.41`, not a unit vector (see "Known limitations").
- Y-sign convention: genie's world is Y-down (`spec/04_scene_graph/DESIGN.md`), so
  "W = up" must bind `"axis_role": "negative_y"`.
- **Gesture**: reads `gesture_recognizer::state(gesture_type)` for the
  binding's named type (see "Multitouch, accelerometer, and gestures"
  above) instead of sampling `digital`/`analog` — `changed`/`phase` come
  straight from the recognizer's own result, bypassing the value-diff
  logic every other kind uses to decide whether to emit.

**Emission** payload fields: `"action"` (string, the action's own name),
`"phase"` (`key_t`: `"started"`/`"canceled"`/`"performed"`, vocabulary
borrowed from Unity's `InputAction.CallbackContext.phase`), `"pressed"`
(`bool`, Button only), `"value"` (`float`, Axis1D only), `"value_x"`/
`"value_y"` (`float`, Axis2D only), or (Gesture only) `"gesture"`/`"x"`/
`"y"`/`"delta_x"`/`"delta_y"`/`"value_x"`/`"value_y"`/`"direction"`/
`"speed"`/`"scale"`/`"delta_scale"`/`"rotation"`/`"delta_rotation"` (see
the gesture section above for which are meaningful per type). `source_id`
is always `key_t{0U}` (global — no per-entity scoping, see "Known
limitations").

**Self-dispatch, with a dynamic channel set.** `event_manager::send()` only
enqueues; `dispatch()` is never invoked implicitly (`spec/08_events/DESIGN.md`)
and no other genie call site dispatches an input-specific channel, so
`tick()`/`debug_tick()` must dispatch its own channels — but unlike a fixed
channel set, input's channel set is **dynamic** (user-configured per
action). Each resolution pass accumulates exactly the channels it actually
sent to, and dispatches only that set — never a bare `dispatch()`, which
would over-eagerly drain unrelated pending events from other subsystems.

**Idempotent across multiple same-frame `tick()` calls**, with no extra
guard needed: resolution diffs freshly-sampled state against the *previous
`tick()` call's* resolved state, not a frame-boundary snapshot. A second
same-frame `tick()` call (no `SDL_PollEvent()` ran between them, so sampled
state is identical) naturally resolves to "no change" and emits nothing.

**Disable/re-enable while held.** `disable_action_map()` drops the disabled
map's resolved-state baseline (every `"<map>/<action>"` entry in
`last_resolved`), not just its enabled-set membership — otherwise
re-enabling a map with a control still physically held would resolve
against the stale pre-disable baseline and see "no change," silently
swallowing the button's `"started"` phase. With the baseline dropped, a
re-enabled map's next resolution always diffs against a fresh
default-constructed state, so a still-held button correctly reports a new
`"started"` event.

**Test-only bypass**, mirroring `physics_manager::debug_step()`:
`debug_set_key_down(key_t, bool)`/`debug_set_axis_value(key_t, float)` inject
digital/analog control state directly (control names are unique across
every device family, so no device qualifier is needed); `debug_inject_touch_points()`
replaces the full active-touch set (a snapshot, not an incremental event);
`debug_advance_time(milliseconds)` moves `debug_tick()`'s own fake clock,
which starts at the epoch and never reads the real `steady_clock` --
gesture tests (tap/long_press/swipe's elapsed-time thresholds) stay fully
deterministic this way. `debug_tick()` resolves + emits against only that
injected state, never touching SDL.

## Wiring

`genie::context` holds `input_manager_ptr input_manager`.
`genie::context::attach_managers()`/`find_manager()` construct/
special-case it exactly like the other services (`spec/05_server/DESIGN.md`),
right after `physics_manager`. `register_engine_classes()`
registers `input_binding`/`input_action`/`input_action_map`/`input_manager`
right after `event_manager` (input's classes depend on nothing
scene-related, unlike audio/physics's component dependencies, so placement
is flexible — grouping with the event system keeps "event producers"
together).

`input_manager::tick()` — unlike `physics_manager::tick(scene&)`/
`audio_manager::tick(scene&)` — takes **no `scene&`**: device input isn't
scoped to any one scene, it's session-global. It is called once per frame by
`update_session()` (`src/imgui/genie_ui_renderer.cpp`), the only per-frame
hook genie has today, **before** every scene-scoped manager's own `tick()`
(not after, unlike audio) — `input_manager::tick()`'s `dispatch()` runs
subscriber handlers *synchronously*, so a script reacting to input this
frame (e.g. calling `rigidbody_component::set_linear_velocity()` from an
`"on_player_jump"` handler) needs that call to land before physics steps
this same frame, not one frame late.

**The web renderer → `input_manager` bridge** (`genie::web_input_source`,
`src/render/web_input_source.hpp`): a small interface, mirroring
`deferred_capable_renderer`'s own "genie-owned interface,
`dynamic_cast` at the call site" pattern (see that file's doc comment).
`web_deferred_renderer` implements it, decoding
`wish::draw_protocol`'s `touch_down`/`touch_move`/`touch_up`/
`touch_cancel`/`motion` message kinds in `begin_frame()`'s existing input
switch into two small `bison::synchronized` buffers (not ImGui `io`
events, unlike mouse/keyboard) and draining them via
`poll_touch_samples()`/`poll_motion_sample()`. `sdl3_gpu_renderer` does
*not* implement the interface (it feeds `input_manager` by sampling SDL3's
own touch/sensor APIs directly instead), so `update_session()`'s
`dynamic_cast<web_input_source*>(&r)` naturally no-ops there. `update_session()`
runs this bridge immediately before `tick()`:
```cpp
if (auto* web_input = dynamic_cast<web_input_source*>(&r)) {
  mgr.ingest_web_touch_samples(web_input->poll_touch_samples());
  if (auto motion = web_input->poll_motion_sample())
    mgr.ingest_web_motion_sample(*motion);
}
```
`web_input_source`'s methods return genie's own plain `web_touch_event`/
`web_motion_sample` (`input_manager.hpp`), not `wish::web_input_event` --
the implementing renderer (which already depends on the wish type to
decode the wire protocol) does that translation, so `input_manager.hpp`
itself never needs `WISH_ENABLE_WEB`.

## Known limitations

1. **No per-entity/local-multiplayer scoping** — `source_id` is always
   `key_t{0U}` (global). Split-screen/local co-op (per-gamepad `source_id`,
   or N independent `input_manager` instances) is unimplemented.
2. **Only the first connected gamepad, and the first accelerometer, are
   sampled** — no multi-gamepad or multi-sensor support.
3. **No mouse relative/locked mode.** Mouse position/delta as a plain analog
   control is in scope; window-relative capture is not — no per-session
   manager currently has access to the renderer's `SDL_Window*` (owned by
   the renderer, not session state). Keyboard/mouse/gamepad also remain a
   no-op under `web_deferred` (unlike touch/gesture/accelerometer, which
   this feature wired up) — no window ever receives real input there for
   SDL to sample.
4. **No diagonal-magnitude normalization for Axis2D** — a WASD diagonal
   press resolves to `(±1,±1)`, not a unit vector.
5. **Cross-map action-name collisions**: the polling API's "first enabled
   map wins" behavior is an accepted ambiguity, not resolved by enforcing
   global name uniqueness.
6. **Gesture thresholds are fixed, not user-configurable** — tap/long_press/
   swipe/pan's timing and distance constants (`input_gesture_recognizer.cpp`)
   have no equivalent of `deadzone`'s per-action tunability.
7. **No gyroscope** — only `SDL_SENSOR_ACCEL`/`DeviceMotionEvent.acceleration`
   are wired up; `SDL_SENSOR_GYRO`/`DeviceOrientationEvent` would need the
   same treatment if a future feature needs rotation-rate input.
8. **No aspect-ratio correction for gesture thresholds** — normalized
   `[0, 1]` touch coordinates make tap/swipe/pan thresholds
   resolution/DPI-independent but not aspect-ratio-aware, the same
   simplification Axis2D's own diagonal-normalization gap already accepts.
9. **No runtime rebinding/persistence API** — plausible later via
   `to_json()`/`to_yaml()` round-tripping a live `input_action_map`
   (`extensions::to_json`/`to_yaml` already exist), not built now.
10. Inherited, not new: like audio/physics, input only ticks while at least
    one `Viewport` is actively rendering a valid scene — genie still has no
    separate game-tick hook independent of `Viewport` rendering.
11. **No automated end-to-end coverage of the browser side** — Playwright/
    the automation module can't reliably synthesize real `TouchEvent`/
    `DeviceMotionEvent`s, so `client.js`'s touch/devicemotion listeners and
    the iOS permission-request flow need a real touch device (or manual
    DevTools sensor overrides) to verify live; only the wire
    protocol/`input_manager`/`gesture_recognizer` layers have automated
    tests.

## Testing

`genie_input_tests`: `test_sdl_input_smoke.cpp` confirms SDL3's
keyboard/mouse/gamepad/touch/sensor global-query APIs work headlessly with
no real device attached; `test_input_config.cpp` covers valid JSON/YAML parsing (a Button
and a composite Axis2D action, multiple maps in one file) and every
validation error path (missing/wrong-typed required fields, unknown
`kind`/`device`/`control`/`axis_role`, malformed JSON); `test_input_manager.cpp`
covers button edge detection (press/no-change/release), the WASD Axis2D
composite's Y-down resolution and its diagonal non-normalization, the same
control driving different actions in different concurrently-enabled maps,
one action fanning out to multiple channels, several maps enabled at once
resolving independently, the polling API, disable/re-enable-while-held, an
end-to-end `load_action_maps()` run against a real file, raw touch/
accelerometer controls driving button/axis actions (via
`debug_inject_touch_points()`/`debug_set_axis_value()`), a "gesture"-kind
action resolved end-to-end through `debug_tick()`, and
`ingest_web_touch_samples()`/`ingest_web_motion_sample()` round-tripping
into resolved actions through a real `tick()` (the only tests in this file
that don't use `debug_tick()`, since web ingestion is deliberately
independent of `sdl_available` — see "Web ingestion runs after SDL
sampling" above). `test_input_gesture_recognizer.cpp` covers the
recognizer standalone (no `input_manager`, no SDL): tap/long_press timing
thresholds, pan's started/performed/canceled lifecycle, swipe's four
directions, pinch scale and rotate angle from synthetic two-finger
sequences, and a second finger aborting single-finger candidacy.

## See also

- [../08_events/DESIGN.md](../08_events/DESIGN.md) — the generic pub/sub mechanism
  (`event_manager::send()`/`subscribe()`/`dispatch()`) that input's
  resolved-action events are published through.
- [../04_scene_graph/DESIGN.md](../04_scene_graph/DESIGN.md) — the Y-down world convention and
  the named-collection mutation pitfall shared by `input_action`/
  `input_action_map`'s `"bindings"`/`"actions"` fields.
- [../07_rendering/DESIGN.md](../07_rendering/DESIGN.md) — `web_deferred_renderer`'s
  frame lifecycle and `deferred_capable_renderer`'s "small genie-owned
  interface" pattern, which `web_input_source` mirrors.
- `wish`'s own `src/web/DESIGN.md` (sibling repo, `extern/wish/src/web/DESIGN.md`
  in this checkout) — the wire protocol's `touch_down`/`touch_move`/
  `touch_up`/`touch_cancel`/`motion` message kinds this feature added.

## Browser (WebAssembly) build

The browser build (spec/20_webassembly/DESIGN.md) runs `sdl3_gl_renderer`
on SDL3's Emscripten port, which turns the browser's keyboard, mouse, touch
and Gamepad API events into ordinary SDL events. `input_manager`'s SDL
polling path therefore works there as on desktop -- unlike `web_deferred`,
where only touch/gesture/accelerometer reach it. Keyboard input needs the
canvas focused; the page shell focuses it on the first pointer press.

