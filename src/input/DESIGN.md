# src/input — device input resolution

See [../../DESIGN.md](../../DESIGN.md) for the overall architecture.

genie's input system resolves raw device state (keyboard, mouse, gamepad)
into named, semantic **actions** — modeled on Unity's Input System (Action
Maps → Actions → Bindings). Raw device state is read via SDL3's
global-query APIs (`SDL_GetKeyboardState()`, `SDL_GetMouseState()`,
`SDL_GetGamepad*()`); no new vendored dependency, since SDL3 is already a
`genie_server` dependency (transitively via `wish_server`, directly via
`sdl3_gpu_renderer`). Scoped to the `sdl3`/`sdl3_gpu` renderer backends —
under `--renderer web`/`web_deferred` there is no SDL events subsystem, so
`input_manager` still exists and ticks without error, but every control
samples as false/zero (a safe no-op, not a crash).

**Known limitation: web input is a no-op.** Wiring `web_deferred_renderer`'s
own `web_input_event` queue through to a session's `input_manager` (renderer
→ per-session manager) is real, unbuilt plumbing.

## Data model (`input_action_map.hpp/.cpp`)

Three `bison::dynamic` classes registered in the `"genie"` namespace,
deliberately bundled in one file pair rather than one class per file (unlike
scene-graph entities, none of these three is ever addressed independently
outside a config asset):

- **`input_binding`** (`"InputBinding"`) — one device control feeding an
  action: `"device"` (`key_t`, default `"keyboard"_key`:
  `"keyboard"`/`"mouse"`/`"gamepad"`), `"control"` (`key_t`, e.g. `"w"_key`,
  `"space"_key`, `"mouse_left"_key`, `"left_stick_x"_key`,
  `"button_south"_key` — validated against `input_controls.hpp`'s canonical
  per-device name tables, resolved to real SDL scancode/button/axis values
  only inside `input_manager.cpp`'s pimpl'd backend), `"axis_role"` (`key_t`,
  default `"none"_key`: `"none"` for a Button or a whole analog axis passed
  straight through, `"positive"`/`"negative"` for an Axis1D composite half,
  `"positive_x"`/`"negative_x"`/`"positive_y"`/`"negative_y"` for an Axis2D
  4-way composite half, e.g. WASD, or `"x"`/`"y"` for a whole analog axis
  feeding one Axis2D component, e.g. a gamepad stick), `"scale"` (`float`,
  default `1.0f`).
- **`input_action`** (`"InputAction"`) — a named, semantic action:
  `"name"` (`std::string`), `"kind"` (`key_t`, default `"button"_key`:
  `"button"`/`"axis1d"`/`"axis2d"`), `"bindings"` (`dynamic_ptr` named
  collection of `input_binding`, via `add_binding()`), `"channels"`
  (`dynamic_ptr` index-keyed collection of plain `key_t` values, mirroring
  `scene`'s `"__layers_order__"` cache pattern of storing bare `key_t`s at
  numeric indices, via `add_channel()` — the `event_manager` channels this
  action's resolved-state changes are sent to), `"deadzone"` (`float`,
  default `0.15f`, axis kinds only).
- **`input_action_map`** (`"InputActionMap"`) — a named group of actions
  enabled/disabled as a unit: `"name"` (`std::string`), `"actions"`
  (`dynamic_ptr` named collection of `input_action`, keyed by the action's
  own name, via `add_action()`).

Every collection field reuses the generic `bdg::genie::set_collection_entry()`/
`remove_collection_entry()` helpers (`src/scene/DESIGN.md`'s "Named-collection
mutation pitfall" applies here too — always replace the field wholesale, never
fetch-and-mutate in place). Nothing tracks or limits reuse: the same control
name may appear in bindings across as many actions/maps as needed, and one
action can fan out to many channels via its `"channels"` collection.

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
`action_value2d()` are each also exposed as bison methods (MIGRATION_PLAN.md
step 7's public-API-surface audit); `action_value2d()`'s `vec2` result comes
back as `"x"`/`"y"` fields.

## Runtime resolution algorithm

**Sampling** (`tick()` only, never `debug_tick()`, below): `SDL_GetKeyboardState()`,
`SDL_GetMouseState()`, `SDL_GetGamepads()`/`SDL_GetGamepadButton()`/
`SDL_GetGamepadAxis()` — SDL3's *global-query* APIs, not push-based
`SDL_Event` forwarding. This needs no renderer-level plumbing change:
`sdl3_gpu_renderer::poll_events()` already calls `SDL_PollEvent()` in a
loop once per frame, which pumps the
queue these global-query functions read from — `input_manager` simply reads
state that already exists by the time it ticks. Only the **first connected
gamepad** is sampled (no per-device `source_id`/local-multiplayer scoping,
see "Known limitations" below).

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
- Y-sign convention: genie's world is Y-down (`src/scene/DESIGN.md`), so
  "W = up" must bind `"axis_role": "negative_y"`.

**Emission** payload fields: `"action"` (string, the action's own name),
`"phase"` (`key_t`: `"started"`/`"canceled"`/`"performed"`, vocabulary
borrowed from Unity's `InputAction.CallbackContext.phase`), `"pressed"`
(`bool`, Button only), `"value"` (`float`, Axis1D only), `"value_x"`/
`"value_y"` (`float`, Axis2D only). `source_id` is always `key_t{0U}`
(global — no per-entity scoping, see "Known limitations").

**Self-dispatch, with a dynamic channel set.** `event_manager::send()` only
enqueues; `dispatch()` is never invoked implicitly (`src/events/DESIGN.md`)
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
every device family, so no device qualifier is needed); `debug_tick()`
resolves + emits against only that injected state, never touching SDL.

## Wiring

`genie::context` holds `input_manager_ptr input_manager`.
`genie::standalone::on_session_created()`/`on_create_object()` construct/
special-case it exactly like the other services (`src/server/DESIGN.md`),
right after `physics_manager`. `register_engine_classes()`
registers `input_binding`/`input_action`/`input_action_map`/`input_manager`
right after `event_manager` (input's classes depend on nothing
scene-related, unlike audio/physics's component dependencies, so placement
is flexible — grouping with the event system keeps "event producers"
together).

`input_manager::tick()` — unlike `physics_manager::tick(scene&)`/
`audio_manager::tick(scene&)` — takes **no `scene&`**: device input isn't
scoped to any one scene, it's session-global. It is still called from both
`render_viewport_forward()`/`render_viewport_deferred()`
(`src/imgui/genie_ui_renderer.cpp`), the only per-frame hook genie has today,
**before** `physics_manager->tick(*sc)` (not after, unlike audio) —
`input_manager::tick()`'s `dispatch()` runs subscriber handlers
*synchronously*, so a script reacting to input this frame (e.g. calling
`rigidbody_component::set_linear_velocity()` from an `"on_player_jump"`
handler) needs that call to land before physics steps this same frame, not
one frame late.

## Known limitations

1. **Web input is a no-op** — wiring `web_deferred_renderer`'s
   `web_input_event` queue through to a session's `input_manager` is real,
   unbuilt plumbing (renderer → per-session manager).
2. **No per-entity/local-multiplayer scoping** — `source_id` is always
   `key_t{0U}` (global). Split-screen/local co-op (per-gamepad `source_id`,
   or N independent `input_manager` instances) is unimplemented.
3. **Only the first connected gamepad is sampled** — no multi-gamepad
   support.
4. **No mouse relative/locked mode.** Mouse position/delta as a plain analog
   control is in scope; window-relative capture is not — no per-session
   manager currently has access to the renderer's `SDL_Window*` (owned by
   the renderer, not session state).
5. **No diagonal-magnitude normalization for Axis2D** — a WASD diagonal
   press resolves to `(±1,±1)`, not a unit vector.
6. **Cross-map action-name collisions**: the polling API's "first enabled
   map wins" behavior is an accepted ambiguity, not resolved by enforcing
   global name uniqueness.
7. **No runtime rebinding/persistence API** — plausible later via
   `to_json()`/`to_yaml()` round-tripping a live `input_action_map`
   (`extensions::to_json`/`to_yaml` already exist), not built now.
8. Inherited, not new: like audio/physics, input only ticks while at least
   one `Viewport` is actively rendering a valid scene — genie still has no
   separate game-tick hook independent of `Viewport` rendering.

## Testing

`genie_input_tests`: `test_sdl_input_smoke.cpp` confirms SDL3's
keyboard/mouse/gamepad global-query APIs work headlessly with no real device
attached; `test_input_config.cpp` covers valid JSON/YAML parsing (a Button
and a composite Axis2D action, multiple maps in one file) and every
validation error path (missing/wrong-typed required fields, unknown
`kind`/`device`/`control`/`axis_role`, malformed JSON); `test_input_manager.cpp`
covers button edge detection (press/no-change/release), the WASD Axis2D
composite's Y-down resolution and its diagonal non-normalization, the same
control driving different actions in different concurrently-enabled maps,
one action fanning out to multiple channels, several maps enabled at once
resolving independently, the polling API, disable/re-enable-while-held, and
an end-to-end `load_action_maps()` run against a real file.

## See also

- [../events/DESIGN.md](../events/DESIGN.md) — the generic pub/sub mechanism
  (`event_manager::send()`/`subscribe()`/`dispatch()`) that input's
  resolved-action events are published through.
- [../scene/DESIGN.md](../scene/DESIGN.md) — the Y-down world convention and
  the named-collection mutation pitfall shared by `input_action`/
  `input_action_map`'s `"bindings"`/`"actions"` fields.
