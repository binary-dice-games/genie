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

**Every device family is sampled from SDL3**, on both of genie's
backends (`sdl3_gpu`, `sdl3_gl`) and in the browser build, where SDL3's
Emscripten port turns browser events into SDL state (see "Browser
(WebAssembly) build" below). The former `web_deferred` backend's
browser-sample bridge (`web_input_source`, `ingest_web_*()`) was removed
with that backend (spec/28_unified_deferred_rendering/DESIGN.md).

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
  (`float`, default `1.0f`), `"scheme"` (`std::string`, keyboard and mouse
  only: the part of the keyboard, see "Players").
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
Every field is always present ("flat, not a tagged union") — only the ones documented for the
actual bound gesture type are meaningful.

## Config format and loading (`input_config.hpp/.cpp`)

Input maps are authored as JSON or YAML sources and baked by the `input_map`
toolchain into a binary `.inputmap` (spec/40_binary_baked_assets); the
engine only reads baked files. JSON is the canonical/documented source
format (mirrors Unity's own `.inputactions` JSON); YAML is there for
hand-editing convenience. A demo map's `.meta` is
`{"toolchain": "input_map", "sources": [{"role": "input_map", "path": "player.json"}]}`
and `genie.project` lists `input/player.inputmap`.

Root shape: `{"action_maps": [ {"name": ..., "actions": [...]}, ... ]}`, each
action `{"name": ..., "kind": ..., "bindings": [...], "channels": [...],
"deadzone": ...}`, each binding `{"device": ..., "control": ...,
"axis_role": ..., "scale": ...}`. Parsing (`src/baked/baked_input_map.hpp`'s
`input_maps_from_json()`/`input_maps_from_yaml()`, shared by the toolchain)
is pure — no file I/O, no SDL — and validates every field, throwing a
descriptive `std::runtime_error` naming the offending map/action/binding and
field on any structural problem or unrecognized
`"kind"`/`"device"`/`"control"`/`"axis_role"` value (validated against
`input_controls.hpp`'s canonical tables), so an invalid map fails the bake.
`input_config.hpp` builds `input_action_map` objects from the validated
records (`parse_action_maps_json()`/`_yaml()` remain for tests).
`input_manager::load_action_maps(path)` resolves @p path against the
session's `resource_dir` (`wish::file_service::resolve_path`, sandboxed),
decodes the baked `.inputmap` (a stale or corrupt file fails with "rebuild
the assets") and `add_action_map()`s every map.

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

## Runtime resolution algorithm

**Sampling** (`tick()` only, never `debug_tick()`, below): `SDL_GetKeyboardState()`,
`SDL_GetMouseState()`, `SDL_GetGamepads()`/`SDL_GetGamepadButton()`/
`SDL_GetGamepadAxis()`, `SDL_GetTouchDevices()`/`SDL_GetTouchFingers()`,
`SDL_GetSensorData()` — SDL3's *global-query* APIs, not push-based
`SDL_Event` forwarding, for every device family including touch/sensor.
This needs no renderer-level plumbing change: `sdl3_gpu_renderer::poll_events()`
already calls `SDL_PollEvent()` in a loop once per frame, which pumps the
queue these global-query functions read from — `input_manager` simply reads
state that already exists by the time it ticks. Up to
`input_controls::kMaxGamepads` gamepads and the **first `SDL_SENSOR_ACCEL`
device** are sampled.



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
the gesture section above for which are meaningful per type). These names and
the channels' are registered, so that scripts can read them. `source_id`
is always `key_t{0U}` (global — no per-entity scoping, see "Known
limitations"). `"player"` (`int32`) is the local player whose device it was, 0
for a device of no player.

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

## Players

Local multiplayer: several people at one screen, a device each. A player is a
number (from 1, the lowest free) and a device name: `"gamepad1"`..`"gamepad8"`,
`"keyboard"`, `"keyboard/<scheme>"` or `"touch"`. `add_player()` and
`allow_joining()` make them; they belong to the session, not to a scene, and the
editor's Stop clears them.

**One map for all.** A game keeps a single "Player" map. Each tick resolves every
action of it once per listener: each player, the devices no player has (0), and
all devices together. The queries' default is the last, so menus, the UI's
navigation and prompts work with any device and did not change; without players
the last two are the same and resolved once. Rejected: a map per player, which
repeats every binding and lets a controls screen change one of them only, and an
`input_manager` per player, which would read the devices several times and give
scripts several objects to ask.

**Every press is told once**, to the one it belongs to. A binding without a
`"scheme"` is heard by a `"keyboard"` player but not by one with a part of the
keyboard: with two of those, Escape stays player 0's instead of pausing twice.

**Joining.** `allow_joining(action, max)` watches that action per device and adds
a player on a rising edge, before the actions are resolved: the new player's
state starts from what is held, so that the press that joined throws nothing.
Buttons held since before joining opened do not count.

**Gamepads** have a slot each, the lowest free when they are plugged in, kept
until they are unplugged. A player keeps its device name meanwhile and reads
neutral; the next gamepad in that slot carries on. All gamepads together read as
the button any presses and the axis pushed furthest.

`player_joined`, `player_left`, `gamepad_connected` and `gamepad_disconnected`
(`"player"`, `"device"`) are sent at the start of the next tick, never from
inside a script's call.

## Injected input (`input_injector.hpp/.cpp`)

Synthetic input for agents (MCP `send_input`/`send_action`) and tests. Each
renderer owns one `input_injector`: a queue of steps, played one per frame so
that nothing polling per frame misses a press, and the state they leave held.
A step reaches two consumers in the same frame:

- **Dear ImGui**, which the editor and the Game UI read, through
  `feed_injected_input()` (`src/imgui/injected_input.hpp`), called between the
  platform backend's NewFrame and `ImGui::NewFrame()`.
- **`input_manager`**, which overlays the held keys, buttons, gamepad controls
  and pointer on the devices it samples (`set_injector()`), and replaces what
  an injected action's bindings resolved to. Gamepad controls name their
  gamepad (`injected_control_name()`, `"gamepad2/button_south"`), which counts as
  plugged in from then on; an action can be one player's
  (`injected_action_name()`, `"Player/Throw#2"`). Events, `action_pressed()` and
  the rest follow as from a device.

SDL events are not synthesised: `tick()` samples SDL's global device state,
which pushed events do not change, and the window would need the focus.
The injected pointer stays where it was put until the person moves the real
mouse; keys and buttons add to the real ones. `set_captured()` holds injected
input back too; `set_text_input_active()` does not hold back injected actions,
which are explicit. An injected action skips deadzones and clamping.

`list_actions()` describes every loaded action for `list_input_actions`.

## Touch controls (`touch_overlay.hpp/.cpp`)

On-screen sticks and buttons from the settings group `"controls"`
(docs/platforms.md). They are settings, not scene components, so a platform
can turn them on without touching a scene.

- `touch_overlay` is free of SDL and ImGui: it lays the controls out, keeps
  each finger that went down on one until it lifts, and sums what they hold
  per action. `input_manager` hands it the sampled fingers first; those it
  keeps never reach the `touchN` controls or the gestures.
- Its values are *added* to what the bindings resolve to (injected actions
  replace), after the action's deadzone; a stick has its own.
- `src/imgui/touch_controls.cpp` draws them over a Game view and calls
  `set_view()`. A frame without that call releases everything, so each reason
  to hide them (paused, captured, open panel, gamepad in use) is in one place.
- A gamepad in use hides them only while no player has the device `touch`
  (`touch_has_player()`). `last_device()` is that of the whole app: in a party
  it changes with every press, and one frame without controls makes the
  finger let go for good.
- SDL makes the first finger down the mouse. Once that finger took a control,
  `owns_pointer()` keeps the mouse button and the pointer from the game up to
  the frame in which it lifts, even when the control goes away before.
- Meanwhile the first other finger that goes down beside the controls is the
  mouse (`pointer()`), until it lifts: `input_manager` writes it to
  `mouse_left`, `mouse_x` and `mouse_y`, and `read_view_pointer()`
  (`src/imgui/viewport_input.cpp`) gives it to the game UI and to the pointer
  events of the world. It is also still a touch, as the first finger is. A
  finger that SDL makes the mouse in that time is not used, so there is one
  pointer at a time.
- The touch controls of the game UI (`spec/44_game_ui/DESIGN.md` section 6.15)
  use the same fingers and the same path to the actions: every frame
  `ui_manager` hands over where they are with `set_targets()` and reads back
  how they are held with `held_target()`. Targets are matched by object id, so
  they may move while held. Without settings, `require_touch_overlay()` makes
  an overlay that has no controls of its own.
- Injected fingers (`injected_step::kind::touch`) join the sampled ones before
  the overlay takes its own. SDL does not make them the mouse, but they can be
  the finger that stands in for it.

## Mouse cursors (`cursor_manager.hpp/.cpp`)

What the pointer looks like over the game ([docs/cursors.md](../../docs/cursors.md)).
`cursor_manager` (`"__GenieCursorManager"`, `context::cursor_manager`, Python's
`genie.cursor`) keeps the chosen `.cursor` asset (`cursor_asset`,
[../03_assets/DESIGN.md](../03_assets/DESIGN.md)), who draws it (`cursor_mode`:
`none`, `system` or `sprite`; the project's `"cursor.mode"` until the game sets
one), and when its animation started. It is thread-safe and knows nothing about windows:
`image(now)` answers which picture to show.

- **The game view asks, the renderer applies.** Drawing a game view that the
  pointer is over calls `deferred_capable_renderer::show_cursor()`; a frame
  without the call shows the usual cursor. So the editor's own panels keep
  theirs, and no state has to be undone when the pointer leaves.
- **A sprite cursor is geometry** (`src/imgui/game_cursor.cpp`): one unlit quad
  after the last layer, so the camera's whole chain applies to it. That is what
  keeps the mouse right under an effect that moves the picture: the cursor and
  what it points at move together, and input stays in the unmoved picture's
  coordinates. The alternative, effects that declare how they move a point, would
  need the warp written twice per effect and composed over the chain; only touch
  would gain from it. Overlay layers (spec/34 3.9) are laid over the chain's
  result, so when one of their quads reaches under the cursor, the cursor goes to
  their list instead of vanishing behind them. The window's own cursor is hidden
  meanwhile (`cursor_image::in_picture()`).
- **`sdl3_cursor`** (`src/render/sdl3_cursor.hpp`), shared by both renderers,
  makes one `SDL_Cursor` per frame when first shown. While the game's cursor
  shows, `ImGuiConfigFlags_NoMouseCursorChange` keeps Dear ImGui's backend from
  setting its own; afterwards the cursor it had set comes back, which matches
  what the backend remembers. SDL's own animated cursors are not used: the
  engine's clock also has to stop at the last frame, and an image per frame
  works on every platform.
- **Real time, not game time**: a cursor belongs to the player, so a paused
  game does not freeze it.
- The cursor and its mode stay across scenes; Stop in the editor resets them.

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
`update_session()` (`src/server/session_tick.cpp`), the only per-frame
hook genie has today, **before** every scene-scoped manager's own `tick()`
(not after, unlike audio) — `input_manager::tick()`'s `dispatch()` runs
subscriber handlers *synchronously*, so a script reacting to input this
frame (e.g. calling `rigidbody_component::set_linear_velocity()` from an
`"on_player_jump"` handler) needs that call to land before physics steps
this same frame, not one frame late.

## Known limitations

1. **No scoping by entity** — `source_id` is always `key_t{0U}` (global);
   which player pressed is in the payload (see "Players").
2. **Only the first accelerometer is sampled.** Gamepads are told apart by the
   order they were plugged in, not recognised by model or serial number.
3. **No mouse relative/locked mode.** Mouse position/delta as a plain analog
   control is in scope; window-relative capture is not — no per-session
   manager currently has access to the renderer's `SDL_Window*` (owned by
   the renderer, not session state).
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
12. **No second pointer** — while the finger SDL turns into the mouse holds a
    touch control, another finger cannot click the game UI.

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
action resolved end-to-end through `debug_tick()`. `test_input_gesture_recognizer.cpp` covers the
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

## Browser (WebAssembly) build

The browser build (spec/20_webassembly/DESIGN.md) runs `sdl3_gl_renderer`
on SDL3's Emscripten port, which turns the browser's keyboard, mouse, touch
and Gamepad API events into ordinary SDL events. `input_manager`'s SDL
polling path therefore works there as on desktop. Keyboard input needs the
canvas focused; the page shell focuses it on the first pointer press.

