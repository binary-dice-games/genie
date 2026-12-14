# 47_gameplay_characters — implementation plan

Design: [DESIGN.md](DESIGN.md). Follow the steps in order, update this plan
before diverging, and tag each step with its result when done. Every step ends
with its tests passing on both renderers where it draws.

**Order across projects:** steps 1-8 here, then all of
[46_network_prediction](../46_network_prediction/PLAN.md), then steps 9-14,
then [48_gameplay_world](../48_gameplay_world/PLAN.md). Prediction comes
before the enemies so that its problems show while little is built on it.

From step 2 on, all runtime state of a character lives in one serializable
struct per object in `gameplay_manager`, and code that runs in a step reads no
rendering, wall-clock or unseeded data (DESIGN 15). Step 9 depends on it.

## Step 1 — Module, simulation clock and stats

**Status: not started.**

**Goal:** a place for gameplay code, a fixed step, and health on any object
(DESIGN 3, 4, 8; spec 46 section 3.3).

**Deliverables:** `src/gameplay/` in `genie_core` with `tests/`
(`genie_gameplay_tests`); `src/net/sim_clock.hpp` (fixed `net.sim_rate`,
accumulator, at most 5 steps, pause and time scale); `gameplay_manager` wired
into `genie::context`, the registry and the frame order of DESIGN 4, with
`debug_step(dt)`; `StatsComponent` with its fields, ratios, regeneration,
levelling and methods; class category `Gameplay`.

**Tests:** clock step counts across uneven frames; stats clamp, regenerate and
level up; component round-trips through `scene::save()`/`load()`; appears
under `Gameplay` in the component list.

## Step 2 — Movement and player controller

**Status: not started.**

**Goal:** a placed object walks and runs, blocked by walls (DESIGN 6, 9).

**Deliverables:** mover queries in `physics_manager`; `body_type: "Character"`;
`CharacterControllerComponent` (abstract, hidden from Add Component) with the
movement fields and the intent; `PlayerControllerComponent` reading input
actions, with press latching between steps; `view`, `input_space`,
`vertical_speed_scale`, `movement_directions`, `run_mode`, acceleration,
pushing between characters; component lookup by base class; a `Player` Create
template; the gameplay input map in new projects and `projects/demo`.

**Tests:** speeds and acceleration; sliding along walls and tile collision; no
tunnelling at high speed; same path at 30 and 144 frames per second; each
input mapping mode; pushing respects `push_weight`; state saves and restores
exactly.

## Step 3 — State machine and animation

**Status: not started.**

**Goal:** the character shows the right animation (DESIGN 5, 5.1).

**Deliverables:** the state machine with `Idle`, `Walk`, `Run`, `Spawn` and
the priority rules; `state`, `state_time`, `facing`, `velocity` fields;
animation naming, directions, fallbacks, `mirror_left`,
`animation_overrides`, `sync_walk_speed` for animated sprites and tilemap
pages; `sprite_component."flip_x"` (quad, normals, picking, on both
backends).

**Tests:** transitions from injected intents; name resolution for every
`directions` value and every fallback; an `idle`-only character; screenshot of
a mirrored lit sprite on both backends.

## Step 4 — Height, jumping and surfaces

**Status: not started.**

**Goal:** jump over gaps and low obstacles (DESIGN 6.1).

**Deliverables:** `pose_component."height"` in drawing, culling bounds,
shadows and picking; ability entry data class with the `Jump` type (the other
types come in step 5); `Jump`, `Fall`, `Land`, `PitFall` states, air control,
air jumps, coyote time; `surface` and `obstacle_height` tile properties;
`SurfaceComponent`; safe-position respawn and `pit_damage`/`pit_kills`;
gap-aware navigation baking; `move_style: Hop`, `flies`, `swims`.

**Tests:** jump arc and distance; clearing a gap and falling short; water with
and without `swims`; landing inside an obstacle; safe position never at an
edge; nav path avoids gaps unless flying; tall sprite stays drawn when height
moves it past the view edge; screenshot of a jump with its shadow.

## Step 5 — Abilities

**Status: not started.**

**Goal:** configurable moves with timing, cost and cancel rules (DESIGN 7).

**Deliverables:** `"abilities"` list, unlocking, costs, cooldowns, windup,
active and recovery, `cancel_into`, combos, charging, input buffering;
`Dash`, `Block`, `Heal` and `Custom` types with their states;
`use_ability`, `add_ability`, `remove_ability`, `set_unlocked`,
`cooldown_left`; `on_use` actions; Inspector editor for the list, sharing the
action-list editor.

**Tests:** each timing phase; refusal on cost, cooldown, lock or airborne;
combo window hit and missed; charge released early and late; dash across a
gap with and without `crosses_gaps`; duplicate id throws; list edits are one
undo step each.

## Step 6 — Hits and damage

**Status: not started.**

**Goal:** characters hurt each other (DESIGN 8).

**Deliverables:** hurtboxes and the one damage pipeline (faction,
invulnerability, block and parry, defense, knockback, poise, stun, death);
`Melee` and `Area` abilities; hit points from atlas pivot points, read without
rendering; `DamageComponent`; `Hurt`, `Stunned`, `Dead` states; `hit_stop`;
collision, hurt and attack-shape gizmos.

**Tests:** one hit per use per target; factions; invulnerability window; block
arc; poise; height misses; a pivot-timed hit lands on the right step with no
renderer; hit order independent of object creation order.

## Step 7 — Projectiles and summoning

**Status: not started.**

**Goal:** ranged attacks (DESIGN 8).

**Deliverables:** `ProjectileComponent` with ray sweep, pierce, bounce,
homing, lobbed arcs and impact prefab; `Ranged` (count, spread, aim assist,
spawn pivot) and `Summon` types; `aim_mode`, lock-on; a projectile template.

**Tests:** no tunnelling at high speed; wall and target impacts; pierce and
bounce counts; spread is reproducible with a seed; `max_alive`; a missing
prefab logs once.

## Step 8 — Scripts and events

**Status: not started.**

**Goal:** scripts can watch and extend characters (DESIGN 11).

**Deliverables:** events and their script callbacks; `modify_damage`;
`obj.player`, `obj.stats`, `obj.character`; remaining methods (`set_state`,
`lock_control`, `face`, `apply_knockback`, `teleport`); `on_damaged`,
`on_death`, `on_level_up` action lists; `docs/gameplay.md`, its README row and
a `docs/scripting.md` section.

**Tests:** each callback fires once with its arguments; veto and scaling;
a script-set stat applies on the next step; methods reachable over RMI.

## Step 9 — Predicted player

**Status: not started.** Needs spec 46 complete.

**Goal:** a player moves instantly on its client and the host decides
(DESIGN 12).

**Deliverables:** `PlayerControllerComponent` implements
`predicted_simulation`; side effects skipped while replaying; host-only
damage, death and stats; replicated fields; remote animation from replicated
state; predicted projectiles; lag-compensated hit tests; the `Player` template
adds a `Predicted` `NetworkComponent`; `player_slot` to peer assignment.

**Tests:** over loopback: no corrections on an ideal link while walking,
jumping, dashing and attacking; convergence with latency and loss; host
knockback corrects the client; one sound and one damage per attack despite
replays; offline behaviour identical to before this step.

## Step 10 — Enemy base and chaser

**Status: not started.**

**Goal:** an enemy notices, chases, attacks and gives up (DESIGN 10).

**Deliverables:** `EnemyControllerComponent` (abstract) with perception,
`ai_state`, target rules, ally alerting, leash, search, patrol, separation,
attack slots, ability selection, throttled `nav_manager` paths, seeded
randomness; `ChaserEnemyComponent`; host-only AI with `Server` authority;
sight and patrol gizmos; `obj.enemy`, `set_target`, target events.

**Tests:** sight angle, walls and hearing; losing and searching; leash
return; path around an obstacle; at most `attack_slots` attacking; same run
with the same seed; client sees replicated enemies and runs no AI.

## Step 11 — Ranged, charger, ambush and patrol enemies

**Status: not started.**

**Goal:** the remaining non-boss types (DESIGN 10.2).

**Deliverables:** the four components with their fields and templates.

**Tests:** ranged keeps its band and holds fire without a clear line; charger
locks direction and stuns on a wall; ambush is untargetable while hidden and
emerges once in range; each patrol pattern.

## Step 12 — Boss

**Status: not started.**

**Goal:** phased bosses from data (DESIGN 10.2).

**Deliverables:** `BossEnemyComponent` with phase list, sequences, intro,
phase-change invulnerability, its Inspector editor and template.

**Tests:** phase thresholds, including skipping two at once; sequence order;
no damage during a change; death in any phase.

## Step 13 — Editor polish

**Status: not started.**

**Goal:** the components are pleasant to set up (DESIGN 13).

**Deliverables:** remaining gizmos; live state and AI state in play mode;
field descriptions checked; `.info` metadata on templates; MCP checked against
the new classes.

**Tests:** editor tests for each template (creates, undoes, saves); every
field has a display name, description and category.

## Step 14 — Demo and measurements

**Status: not started.**

**Goal:** an example to play and known costs.

**Deliverables:** `scenes/action.scene` in `projects/demo` generated by
`tools/demo_content` (with any original art it needs), in the hub menu;
`docs/gameplay.md` completed; timings for 50 and 200 active enemies in the
performance panel, recorded here.

**Tests:** headless demo screenshot run on both backends; a scripted playthrough
where the player kills an enemy.

## Completion Criteria

- A player and all six enemy types work in a new project with no script.
- Jumping, abilities and combat behave the same offline and over a network.
- Every step's tests pass; `docs/gameplay.md` and README are current.
