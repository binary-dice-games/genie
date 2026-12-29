# 15_coroutines — coroutine-based multi-frame game logic (`src/scripting`)

See [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md) for the overall architecture.

## Why a coroutine primitive

Every other genie subsystem models multi-frame behavior as its own
per-object state machine owned by a manager: `animation_manager`'s
`anim_track` (frame index, elapsed time), `physics_manager`'s Box2D bodies,
`input_manager`'s held-button phases (see each subsystem's own `DESIGN.md`).
That shape fits a fixed, built-in engine feature, but it does not scale to
*arbitrary game logic* — "move to a position, then play an animation, then
wait until the player presses a button" turns into a hand-rolled `enum
class state { moving, animating, waiting }` plus a per-object switch
statement the moment it spans more than one frame, and becomes unreadable
once two or three such sequences interleave.

`genie::coroutine` (`coroutine.hpp`) and `genie::coroutine_manager`
(`coroutine_manager.hpp/.cpp`) let a game script — ordinary C++, e.g. an
`object` subclass method or a free function it calls — express multi-frame
logic as a single straight-line function, modeled on Unity's `IEnumerator`
coroutines (`StartCoroutine()`, `yield return`) but built on real C++20
stackless coroutines (`co_await`/`co_return`) instead of an interpreted
bytecode/iterator protocol. `std::coroutine` is part of the C++20 standard
library genie already requires, so no new vendored dependency or bison
capability was needed. `coroutine` itself is never a `bison::dynamic` — it's
a pure C++ control-flow primitive, not scene-graph or host-application-
reachable state — only `coroutine_manager`, the thing that *drives*
coroutines, is one, for the same reason every other per-session driver is.

## `coroutine` (`coroutine.hpp`)

`coroutine` is the return type of any C++20 coroutine function written
against this header. Calling such a function does **not** run any of its
body: per C++20 semantics the call allocates a heap frame, and
`promise_type::initial_suspend()` (`std::suspend_always`) immediately
suspends before any user code runs, so the caller gets back a `coroutine`
representing "not started yet." The body only executes once something
calls `resume_step()` (private, `friend`ed to `coroutine_manager` —
application code never resumes a handle directly).

**Yield instructions** (`yield_instruction`, a `std::variant`) are what a
suspended coroutine is currently waiting on, recorded into
`promise_type::pending` by an overload of `await_transform()`:

- `wait_frames{n}` — resume after `n` further `coroutine_manager` ticks.
  `wait_frames(1)` is the coroutine equivalent of Unity's `yield return
  null`: wait for the next frame.
- `wait_seconds{s}` — resume once `s` seconds of tick dt have accumulated
  (mirrors `animation_manager`'s wall-clock accumulator, same
  `kMaxDtSeconds` stall-clamp precedent).
- `wait_until{predicate}` — resume once `predicate()` first returns `true`,
  re-tested once per tick (covers Unity's `WaitUntil`/`WaitWhile` pair;
  negate the predicate for "wait while"). An empty predicate is treated as
  always-true, resuming on the next tick.
- `wait_for_coroutine{nested}` — composition: `co_await
  some_other_coroutine_function(...)` (rather than one of the three
  primitives above) is itself overloaded on `await_transform(coroutine)`,
  which wraps the awaited coroutine in this instruction. The outer
  coroutine stays suspended until the nested one runs to completion, as if
  the nested body had been inlined at the `co_await` point — this is what
  lets "move, then animate" be written as two small coroutine functions
  composed by a third (see the worked example below).

Every `wait_*` primitive always suspends (`await_transform()` returns
`std::suspend_always`); it is `coroutine_manager::tick()`, not the awaiter
itself, that decides when a pending instruction is satisfied and calls
`resume_step()` again. This keeps all scheduling policy — and all knowledge
of "what a tick's dt is" — in one place instead of duplicated across every
awaiter type.

**Ownership.** `coroutine` is move-only: destroying an owning `coroutine`
destroys its underlying `std::coroutine_handle` (and, transitively, any
nested `coroutine` it was itself `co_await`-ing, since a
`wait_for_coroutine::nested` lives inside the outer's own promise/frame) —
the "cancel by dropping" semantics `coroutine_manager::stop()` relies on: it
just erases the `running_` entry and drops its `coroutine`. A coroutine that
stops itself is still executing, so it is dropped at its next suspension point.

## `coroutine_manager` (`coroutine_manager.hpp/.cpp`)

Per-session singleton, registered `"__GenieCoroutineManager"`, reachable as
`genie::context::coroutine_manager` — constructed and wired in exactly
where `animation_manager`/`input_manager`/... are (`spec/05_server/DESIGN.md`).

`start(coroutine)` resumes its argument synchronously, once, right there in
the call — matching `StartCoroutine()`'s "runs up to the first yield
immediately" contract — then, if the coroutine is still running, tracks it
in `running_` (an id-keyed vector, not an id-keyed map: coroutine counts are
expected to stay small enough that linear `stop()`/`is_running()` lookups
are simpler than a hash map for no real cost). `tick()` (wall-clock dt, the
same `kMaxDtSeconds`-clamped accumulator `animation_manager` uses) /
`debug_step(dt_seconds)` (deterministic, test-only, mirrors
`physics_manager::debug_step()`) then walk `running_` once per call: for
each entry, `ready_to_resume()` inspects the coroutine's current
`yield_instruction` (advancing `wait_frames`/`wait_seconds` bookkeeping
stored *inside* the instruction itself — no separate per-entry timer struct
needed), and `resume_step()` is called only when it reports ready. A
finished coroutine (`done()` true after resuming) is erased from `running_`
the same tick. A body may start and stop coroutines while it runs, so the walk
goes over a copy of the (shared) entries: one started during a tick is first
resumed in the next, and one stopped during a tick is not resumed any more.

`wait_for_coroutine` is driven by the same `ready_to_resume()` function,
called recursively on `nested`, so composition works to arbitrary depth
with no special-casing in `tick()`'s main loop. The first tick after a
coroutine composes another one (`started_ == false`) always resumes the
nested coroutine once unconditionally — mirroring `start()`'s own "begins
immediately" contract for the top-level case: `co_await move_to(...)`
should start moving the same tick the outer coroutine reaches that line,
not one tick later.

**Tick ordering** (`update_session()`, `src/server/session_tick.cpp`):
session-global, not per-scene (`tick()` takes no `scene&`), mirroring
`input_manager`'s own "not inherently tied to any one scene" reasoning.
Ticked once per frame, after
`input_manager::tick()` (so a coroutine reacting to this frame's resolved
input via `action_pressed()` sees current state) and before
`physics_manager::tick()` (so anything a coroutine sets this frame — e.g. a
position via `pose_component::set_position()` — is already in place for
this same frame's physics step) — the same placement rationale
`input_manager` itself uses relative to physics.

**Threading & exceptions.** Single-threaded, cooperative, no OS thread or
fiber: every resume runs synchronously to the next suspension point on the
calling thread (the same render thread `update_session()`/`render_viewport_*`
run on). A coroutine
body's exception is captured by `promise_type::unhandled_exception()` and
rethrown from whichever `resume_step()` call resumed it
(`start()`/`tick()`/`debug_step()`) — mirroring
`physics_manager::call_trigger_method()`/`animation_manager::fire_event()`'s
existing precedent of not catching exceptions from script-reachable calls
internally. `coroutine_manager::step_all()` still catches-and-rethrows
around each `resume_step()` call, not to swallow the exception, but to
guarantee a finished (thrown) coroutine is erased from `running_` before the
exception reaches the caller — otherwise a throwing coroutine would leave a
`done() == true` entry stuck in `running_` forever. One misbehaving
coroutine can still abort the rest of that `tick()` call's iteration
(remaining coroutines resume next tick); this is an accepted v1 limitation,
not a guarantee that every other running coroutine still advances the same
frame.

## Worked example: move, then animate

```cpp
genie::coroutine move_to(genie::pose_component& pose, float target_x, float target_y, float step) {
  while (true) {
    genie::vec2 pos = pose.get_as<genie::vec2>("position"_key, {});
    float dx = target_x - pos.x, dy = target_y - pos.y;
    float dist = std::sqrt(dx * dx + dy * dy);
    if (dist <= 0.01f) {
      pose.set_position(target_x, target_y);
      co_return;
    }
    float t = std::min(1.0f, step / dist);
    pose.set_position(pos.x + dx * t, pos.y + dy * t);
    co_await genie::wait_frames(1); // resume next tick
  }
}

genie::coroutine play_animation(genie::animated_sprite_component& anim, std::string name, float duration) {
  anim.as<std::string>("animation"_key) = name;
  co_await genie::wait_seconds(duration);
}

// One straight-line function, spanning as many frames as movement takes:
genie::coroutine attack_sequence(genie::pose_component& pose, genie::animated_sprite_component& anim, float tx, float ty) {
  co_await move_to(pose, tx, ty, /*step=*/5.0f);
  co_await play_animation(anim, "attack", /*duration=*/0.5f);
}

// Somewhere with access to the running instance's coroutine_manager (e.g.
// an object subclass method, reachable via genie::context in-process):
gs.coroutine_manager->start(attack_sequence(*pose, *anim, 10.0f, 0.0f));
```

`src/scripting/tests/test_coroutine_manager.cpp`'s
`MoveThenPlayAnimationExample` test exercises this exact shape end to end,
deterministically, via `debug_step()`.

## See also

- [../04_scene_graph/DESIGN.md](../04_scene_graph/DESIGN.md) — `pose_component`/
  `animated_sprite_component`, the fields a coroutine typically drives.
- [../14_animation/DESIGN.md](../14_animation/DESIGN.md) — `animation_manager`,
  the frame-based driver `play_animation()`-style coroutines hand off to
  once an animation starts playing.
- [../05_server/DESIGN.md](../05_server/DESIGN.md) — per-session manager wiring
  and `genie::context`.
