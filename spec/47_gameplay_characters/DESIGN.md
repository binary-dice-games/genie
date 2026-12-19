# 47_gameplay_characters — player, enemy and combat components

Status: proposed. Implementation steps: [PLAN.md](PLAN.md).

Builds on [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md),
[04](../04_scene_graph/DESIGN.md) (components),
[11](../11_physics/DESIGN.md) (collision), [12](../12_input/DESIGN.md) (actions),
[14](../14_animation/DESIGN.md) and [45](../45_animated_tilemap/DESIGN.md)
(animated sprites, tilemap pages), [27](../27_sprite_sorting/DESIGN.md)
(pivot events), [17](../17_navigation/DESIGN.md) (pathfinding),
[23](../23_scripting/DESIGN.md) (scripts),
[39](../39_networking/DESIGN.md) and
[46](../46_network_prediction/DESIGN.md) (multiplayer).
World components (pickups, doors, camera, spawners) are
[../48_gameplay_world/DESIGN.md](../48_gameplay_world/DESIGN.md).

## 1. Purpose and scope

Built-in components that make a playable character or enemy by setting fields,
without scripts or a compiler. First genre: top-down and isometric action
(Zelda, Hades, Mina the Hollower). The base is genre-neutral so a side-view
movement model can be added later.

In scope: character base, player controller, enemy controllers, abilities,
stats, damage, projectiles, jumping over gaps, single player and multiplayer.

Not in scope: side-view platformer movement (levels and ramps exist since
spec 54; a character walks them with `FloorAgentComponent`), turn-based or grid-step movement, user-editable state
graphs, behaviour trees.

Owns `src/gameplay/` (components, `gameplay_manager`, combat, AI, tests),
linked into `genie_core`. All component classes carry the class category
**`Gameplay`**, so they form their own group in Add Component.

## 2. Design goals

1. A playable character from fields only; scripts extend, never required.
2. One state machine and ability system shared by players and enemies.
3. The same game runs offline and client-server with no change.
4. Every parameter is a bison field with a default that plays reasonably.
5. Works with `AnimatedSpriteComponent` and animated `TilemapComponent`
   characters, and with any subset of animations.

## 3. Key abstractions

```
CharacterControllerComponent        abstract: movement, states, abilities, animation
 |- PlayerControllerComponent       intent from input actions
 `- EnemyControllerComponent        abstract: perception, targeting, leash
     |- ChaserEnemyComponent        closes in and attacks
     |- RangedEnemyComponent        keeps a distance band and shoots
     |- ChargerEnemyComponent       telegraphs, rushes in a straight line
     |- AmbushEnemyComponent        hidden or fixed until a target is near
     |- PatrolEnemyComponent        follows a pattern, ignores targets
     `- BossEnemyComponent          phases and ability sequences
StatsComponent                      health, energy, experience, faction, hurtbox
DamageComponent                     damage on touch (spikes, traps, lava)
ProjectileComponent                 a moving hit
```

A controller only produces an **intent** (move vector, aim vector, wanted
ability). Everything after the intent is in the base, so AI, input and network
commands are interchangeable.

`gameplay_manager` (`"__GenieGameplayManager"`, a session singleton) owns all
runtime state keyed by object id (timers, velocity, AI memory, hit lists).
Components hold configuration, plus the runtime values that UI, scripts and
replication must see, registered `ScriptReadOnly`.

`StatsComponent` is separate from the controller so crates, doors and bosses'
parts can take damage without being characters. A controller without one
cannot be hurt.

### 3.1 Which enemy to use

| Genre example | Component | Settings that make it |
|---|---|---|
| Soldier, skeleton, wolf | Chaser | melee abilities |
| Hopping slime | Chaser | `move_style: Hop` |
| Shield knight | Chaser | a `Block` ability |
| Archer, mage, spitter | Ranged | `Ranged` abilities, distance band |
| Bull, beetle, rhino | Charger | |
| Turret, plant, burrower, mimic | Ambush | `hidden`, `mobile: false` |
| Bat, ghost | Chaser or Patrol | `flies: true` |
| Blade trap, moving saw, roaming critter | Patrol | plus `DamageComponent` |
| Summoner | Ranged | a `Summon` ability |
| Boss | Boss | phases |

Traits (flying, hopping, shields, summoning) are fields or abilities, not
classes. A new class is justified only by a different decision loop.

## 4. Data flow

Frame order, inside spec 39 section 13.1:

```
input_manager.tick()
network_manager.receive()
gameplay_manager.tick()      # fixed steps (spec 46 section 3.3):
                             #   intent -> state machine -> movement -> abilities -> hits
script_manager.tick()
... animation, physics, navigation, audio ...
```

Scripts therefore read this frame's state; what they set (a stat, a lock,
a forced state) applies on the next step. It runs only while the simulation
runs.

## 5. State machine

One state at a time, in the read-only `"state"` field, with `"state_time"`.

| State | Entered when | Leaves to |
|---|---|---|
| `Idle` | no movement intent | any |
| `Walk`, `Run` | movement; run action or speed above walk | any |
| `Jump`, `Fall` | jump ability; past the apex | `Land` |
| `Land` | it is back on its floor (section 6.1) | `Idle`, `Walk` |
| `Dash` | dash ability | `Idle`, `Walk` |
| `Charge` | holding a chargeable ability | `Attack` |
| `Attack` | ability windup, active, recovery | `Idle`, next combo step |
| `Block` | block ability held | `Idle` |
| `Interact` | interaction (spec 48) | `Idle` |
| `Hurt` | damaged and poise broken | `Idle` |
| `Stunned` | stun applied, or a charger hits a wall | `Idle` |
| `PitFall` | on a gap or water while grounded | respawn or `Dead` |
| `Spawn` | created or respawned | `Idle` |
| `Dead` | health reaches 0 | `Spawn` |

Priority when several apply: `Dead` > `PitFall` > `Stunned` > `Hurt` >
ability > movement. An ability can be cancelled only by what its `cancel_into`
lists. A press up to `input_buffer_time` early is remembered.

### 5.1 Animation

The controller drives the visual on its own object, or on the child named by
`"visual"`: `AnimatedSpriteComponent."animation"`, or
`TilemapComponent."page"`.

- Name: `<state or ability animation>_<direction>`, lower case:
  `walk_down`, `sword_left`.
- `"directions"`: `One`, `Side` (left/right), `Four`, `Eight`. Isometric art
  uses `down_right`, `down_left`, `up_right`, `up_left` (`Diagonal`).
- `"mirror_left": true` plays the right-facing animation flipped.
- Fallbacks, in order: without direction; `Run` to `walk`; `Fall`, `Land` to
  `jump`; then `idle`. A character with one `idle` animation still works.
- `"animation_overrides"`: map of state to animation name, for art with other
  naming.
- Playback speed of `walk`/`run` scales with actual speed when
  `"sync_walk_speed"` is on.

## 6. Movement

Characters are **not** Box2D dynamic bodies. A kinematic mover collides a
circle (`b2World_CollideMover` / `CastMover`, behind `physics_manager`) with
static geometry and writes `pose_component`. It is exact to tune, feels the
same at any frame rate and can be replayed for prediction. Characters push
each other apart softly by `"push_weight"`. An object's `RigidbodyComponent`
with the new `body_type: "Character"` follows the pose and exists so triggers
and other bodies see it.

| Field | Default | Meaning |
|---|---|---|
| `view` | `TopDown` | `TopDown` or `Isometric`: maps input and facing. |
| `input_space` | `Screen` | `Screen`, or `Grid` (up follows the isometric axis). |
| `vertical_speed_scale` | `1.0` | Screen-up/down speed factor (0.5-0.75 for isometric). |
| `movement_directions` | `Free` | `Free`, `Eight`, `Four`. |
| `walk_speed`, `run_speed` | `90`, `150` | World units per second. |
| `run_mode` | `Hold` | `None`, `Hold`, `Toggle`, `Always`, `Analog`. |
| `acceleration`, `deceleration` | `900`, `1200` | 0 = instant. |
| `turn_locks_facing` | `false` | Keep facing the aim while moving (strafe). |
| `radius`, `body_offset` | `6`, `[0, 0]` | Collision circle. |
| `push_weight` | `1` | 0 = cannot be pushed. |
| `knockback_resistance` | `0` | 0 to 1. |
| `flies` | `false` | Ignores gaps, water and low obstacles. |
| `move_style` | `Smooth` | `Hop` moves in discrete hops (`hop_distance`, `hop_height`, `hop_pause`). |
| `swims` | `false` | Water is walkable, at `swim_speed`. |

### 6.1 Height, jumping and gaps

(Revised after [../56_scene_grid/DESIGN.md](../56_scene_grid/DESIGN.md):
positions are `(x, y, z)` and `z` is already the height, so no `"height"`
field is added.) A character's **air height** is its `z` above the floor
under it (the floor its `FloorAgentComponent` found, else its level's floor).
`z` is replicated and interpolated; the renderer already lifts what it draws
and casts its shadow from the raised card (spec 33); collision, sorting and
picking stay at the ground position of its slice.

- **A jump never changes the slice.** The slice rule (spec 56 section 3.3)
  keeps an object on its level while it is less than one cell above the
  floor, so `jump_height` is clamped below the scene's `"cell_size"` (one
  warning). A jump that must reach a higher level goes up a ramp or is a
  scripted move.
- **The floor agent pauses while airborne.** The character base tells its
  `FloorAgentComponent` it is airborne, so `follow_floors()` does not pull it
  down; on landing it resumes and picks the floor under it.

A jump (section 7) raises `z` by up to `jump_height` over `jump_duration`, carrying
`jump_distance` when started moving, with `air_control` (0 to 1).

The floor under a character has a **surface**:

| Surface | Effect while on its floor (air height 0) |
|---|---|
| `Ground` | Normal. |
| `Gap` | `PitFall`. |
| `Water` | `PitFall`, unless `swims`. |
| `Hazard` | Damage over time (`surface_damage`). |
| `Ice`, `Mud` | Acceleration and speed factors. |

A surface comes from a tile's `"surface"` property (spec 30 custom
properties) or a `SurfaceComponent` zone. Airborne characters ignore surfaces.
A low obstacle has `"obstacle_height"` (tile property or `RigidbodyComponent`
field, 0 = full wall): a character higher than it passes over. Landing inside
one returns it to the take-off point.

`PitFall` plays `fall`, costs `pit_damage` and returns the character to the
last safe position: grounded, on `Ground`, a `radius` from any edge, held for
0.2 s. Enemies die by default (`pit_kills`).

`coyote_time` (0.1 s) allows a jump just after leaving ground. Navigation bakes
`Gap` and `Water` as blocked except for agents that fly or swim.

## 7. Abilities

`"abilities"` is an ordered list of `AbilityEntry` items, edited in the
Inspector like a UI action list (spec 44 section 8.1). Entries can be added,
unlocked or swapped at run time.

Common fields:

| Field | Default | Meaning |
|---|---|---|
| `id` | | Unique name (`"sword"`). |
| `type` | `Melee` | `Melee`, `Ranged`, `Area`, `Dash`, `Jump`, `Block`, `Heal`, `Summon`, `Custom`. |
| `action` | | Input action name (players). |
| `unlocked` | `true` | Locked entries do nothing. |
| `animation` | `id` | |
| `windup`, `active`, `recovery` | `0.1`, `0.1`, `0.2` | Seconds. |
| `cooldown` | `0` | |
| `cost_resource`, `cost` | `None`, `0` | `health`, `energy`, `stamina`, or `item:<key>` (spec 48). |
| `move_factor` | `0` | Speed multiplier while performing. |
| `usable_airborne` | `false` | |
| `cancel_into` | `"Dash"` | Ids or types that may interrupt recovery. |
| `combo_next`, `combo_window` | `""`, `0.3` | Chain to another entry. |
| `charge_time`, `charged_id` | `0`, `""` | Hold to use another entry. |
| `hit_stop`, `camera_shake` | `0`, `0` | Feedback on a hit; presentation only. |
| `on_use` | | Action list (spec 44): sounds, effects, anything else. |

By type:

| Type | Fields |
|---|---|
| Melee, Area | `damage`, `knockback`, `stun`, `shape` (`Arc`/`Box`/`Circle`), `range`, `arc`, `offset`, `hit_interval` |
| Ranged | `projectile` (prefab), `count`, `spread`, `aim_assist`, `spawn_point` (pivot name) |
| Dash | `distance`, `duration`, `invulnerable_time`, `crosses_gaps`, `charges`, `charge_recovery` |
| Jump | `jump_height`, `jump_distance`, `jump_duration`, `air_control`, `air_jumps` |
| Block | `block_arc`, `damage_reduction`, `parry_window` |
| Heal | `amount` |
| Summon | `prefab`, `count`, `max_alive`, `radius` |
| Custom | timing and animation only; a script does the rest |

**When a hit is active.** By default during `active`. If the animation frames
have a pivot point named `hit` (or the entry's `hit_point`), the hit happens
at that point on the frame that publishes it (spec 27 section 3.6), so art
controls timing and position. The timing fields still bound the state.
The host must not depend on rendering for this: `gameplay_manager` reads the
points from the atlas and the animation clock.

## 8. Stats and damage

`StatsComponent`:

| Field | Default | Meaning |
|---|---|---|
| `health`, `max_health` | `100`, `100` | |
| `health_regen`, `regen_delay` | `0`, `3` | |
| `energy`, `max_energy`, `energy_regen` | `100`, `100`, `10` | |
| `stamina`, `max_stamina`, `stamina_regen` | `100`, `100`, `30` | |
| `experience`, `level` | `0`, `1` | |
| `xp_base`, `xp_growth` | `100`, `1.5` | Experience for the next level. |
| `health_per_level`, `damage_per_level` | `0`, `0` | |
| `damage_scale`, `defense` | `1`, `0` | Dealt multiplier; flat reduction. |
| `invulnerable_time` | `0.5` | After a hit. |
| `poise` | `0` | Damage absorbed before `Hurt`. |
| `faction` | `Neutral` | `Player`, `Enemy`, `Neutral` (hurt by both), or a custom key. |
| `hurt_radius`, `hurt_offset`, `hit_height` | `6`, `[0, 0]`, `16` | |
| `death_effect`, `destroy_on_death`, `destroy_delay` | none, `true`, `1` | |
| `on_damaged`, `on_death`, `on_level_up` | | Action lists. |

Methods: `damage(amount, source, knockback_x, knockback_y)`, `heal`,
`add_experience`, `kill`, `revive`. Changes through methods raise events;
direct field writes only clamp.

Damage is resolved by `gameplay_manager` in one place: faction, invulnerability,
block, `defense`, health, knockback, poise, death. One ability use hits a
target once. Hit shapes are tested by the manager against hurtboxes, not by
Box2D sensors, so hits are ordered, deterministic and lag compensated.
Air height matters: a ground attack misses a target above its `hit_height`.

`ProjectileComponent`: `speed`, `lifetime`, `damage`, `knockback`, `pierce`,
`bounces`, `homing`, `arc_height` (lobbed, lands as `Area`), `radius`,
`on_impact` prefab, `breaks_on_wall`. It sweeps with `ray_cast` per step.

`DamageComponent`: `damage`, `knockback`, `interval`, `radius`, `faction`,
`active`. Contact damage for enemies and traps.

## 9. Player controller

| Field | Default | Meaning |
|---|---|---|
| `move_action`, `run_action`, `aim_action` | `Move`, `Run`, `Aim` | |
| `aim_mode` | `Facing` | `Facing`, `Pointer`, `Stick`, `AutoTarget`. |
| `lock_on_action`, `lock_on_range` | `""`, `120` | |
| `player_slot` | `0` | Which local or network player drives it. |
| `input_buffer_time` | `0.15` | |

It never reads devices; only input actions, so rebinding, gamepads and touch
work unchanged. A new project gets an input map with these actions plus
`Jump`, `Attack`, `Ranged`, `Dash`, `Block`, `Interact`.

The **local player** is the player object owned by this app. UI, camera and
prompts refer to it (spec 48 section 7).

## 10. Enemy controllers

### 10.1 Shared by all

Behaviour state, read-only `"ai_state"`: `Idle`, `Patrol`, `Alert`, `Engage`,
`Search`, `Return`.

| Field | Default | Meaning |
|---|---|---|
| `sight_range`, `sight_angle` | `120`, `360` | |
| `needs_line_of_sight` | `true` | By ray cast. |
| `hearing_range` | `40` | Notices regardless of view. |
| `alert_time` | `0.4` | Visible reaction before engaging. |
| `alert_allies_radius` | `80` | |
| `lose_time` | `3` | Then `Search` the last seen point. |
| `leash_range` | `300` | Then `Return`; 0 = never. |
| `target_rule` | `Nearest` | `Nearest`, `LowestHealth`, `LastAttacker`. |
| `patrol` | `None` | `None`, `Wander`, `Path`, with `patrol_path`, `wander_radius`, `wait_time`. |
| `attack_delay` | `[0.5, 1.5]` | Random pause between attacks. |
| `attack_slots` | `0` | At most N enemies of one group attack a target at once; 0 = no limit. |
| `group` | `""` | |
| `separation` | `12` | Keeps enemies from stacking. |

An enemy picks among its ready abilities whose `ai_min_range` to
`ai_max_range` holds the target, weighted by `ai_weight`. It steers straight
with line of sight and uses `nav_manager` paths otherwise, replanning at most
every 0.25 s, spread over frames. Randomness comes from a per-session seeded
generator.

### 10.2 Per class

| Component | Fields | Behaviour |
|---|---|---|
| Chaser | `stop_distance`, `circle_target` | Approach, attack, optionally circle while waiting. |
| Ranged | `min_distance`, `max_distance`, `strafe`, `retreat_speed` | Keeps the band, needs a clear line to shoot. |
| Charger | `charge_range`, `telegraph_time`, `charge_speed`, `charge_distance`, `charge_damage`, `wall_stun` | Locks the direction at the end of the telegraph. |
| Ambush | `trigger_range`, `hidden`, `mobile`, `emerge_time`, `hide_after` | Untargetable while hidden. |
| Patrol | `pattern` (`Path`, `Bounce`, `Orbit`, `Random`), `speed` | No perception. |
| Boss | `phases`: list of `{below_health, abilities, sequence, speed_factor, on_enter}`, `intro_time`, `display_name` | Plays sequences; invulnerable during phase change. |

## 11. Public API contract

Methods on every controller (scripts, RMI, MCP): `set_state(state, duration)`,
`lock_control(seconds)`, `unlock_control()`, `face(x, y)`,
`apply_knockback(x, y)`, `use_ability(id)`, `add_ability(entry)`,
`remove_ability(id)`, `set_unlocked(id, bool)`, `cooldown_left(id)`,
`teleport(x, y)`. AI controllers add `set_target(object)`. Read-only fields:
`state`, `state_time`, `facing`, `velocity`, `grounded`, `ability`.
`StatsComponent` also exposes `health_ratio`, `energy_ratio`,
`experience_ratio`.

Events (`event_manager`, `source_id` = the character) and script callbacks:

| Event | Callback |
|---|---|
| `state_changed` | `on_state_changed(old, new)` |
| `ability_started`, `ability_ended` | `on_ability(id, phase)` |
| `hit_dealt` | `on_hit(target, damage)` |
| `damaged`, `healed` | `on_damaged(source, amount)`, `on_healed(amount)` |
| `died` | `on_death(source)` |
| `level_up` | `on_level_up(level)` |
| `target_acquired`, `target_lost` | `on_target(target)` |

`obj.player`, `obj.enemy` and `obj.stats` are script aliases; `obj.character`
finds whichever controller the object has. A character's script may veto or
change damage with `modify_damage(source, amount) -> float` (host only).

An invalid ability id or missing projectile prefab logs once and does nothing.
`add_ability` with a duplicate id throws.

## 12. Multiplayer

| Object | `NetworkComponent.authority` | Simulated |
|---|---|---|
| Player | `Predicted` | owner predicts, host decides (spec 46) |
| Enemy | `Server` | host; others interpolate |
| Projectile | `Server` | host; the shooter shows a predicted copy |

- `PlayerControllerComponent` implements `predicted_simulation`. Its command
  is move, aim and the pressed/held abilities; its state is everything in
  `gameplay_manager` for that object.
- Predicted: movement, jumps, dashes, ability timing and animation, costs and
  cooldowns. Host only: damage, death, stats, AI, loot, spawns.
- Replicated by default: `state`, `state_time`, `facing`, `ability`, pose and
  `z`; every `StatsComponent` value.
- Non-authority apps derive animation from those fields and never run AI or
  damage.
- Editor templates add the `NetworkComponent` with the right authority.
  Offline it has no effect.

## 13. Editor

Create menu templates (Player, each enemy, projectile) with placeholder
abilities; gizmos for collision and hurt circles, attack shapes, sight,
ranges and patrol paths; live state and AI state in play mode. `.info`
metadata and MCP work by reflection.

## 14. Design decisions

- **D1. Built into the engine**, not an extension: releases have no compiler,
  and the user builds games without code.
- **D2. One base class for player and enemy**, which differ only in where the
  intent comes from.
- **D3. Abilities are a list, not one `can_x` field per move**, so items and
  unlocks need no engine change. Rejected: one component per ability (an
  object holds one component per class).
- **D4. Built-in state machine**, not an editable graph: transitions carry
  gameplay rules that must match between client and host.
- **D5. Kinematic mover, not dynamic bodies** (section 6).
- **D6. Air height is pose `z` above the floor, within one slice.** A jump
  stays in its level's physics world (spec 56 section 3.3); moving between
  levels is the floor agent's job on ramps (spec 54). Rejected: a separate
  `"height"` field (spec 56 D3/D4: one position, no second height).
- **D7. Own hit tests**, not triggers (section 8).

## 15. Constraints and invariants

- Components hold no live state; no `object*` is kept across steps.
- `step` paths never read rendering, wall-clock time or an unseeded generator.
- Side effects are skipped while replaying (spec 46 section 3.2).
- Only the authority changes stats.
- Identical on both renderers, Linux, MSYS2, MSVC and wasm.

## 16. Integration boundaries (engine changes this needs)

| Area | Change |
|---|---|
| `floor_agent_component`, `physics_manager` | Airborne pause of floor following; `jump_height` below the scene cell (section 6.1). |
| `sprite_component` | `flip_x` (tilemaps have it). |
| `physics_manager`, `rigidbody_component` | Mover queries, `Character` body type, `obstacle_height`. |
| `tileset` / `tilemap`, `nav_manager` | `surface` and `obstacle_height` tile properties; gap-aware baking. |
| `animation_manager` | Frame pivot points readable without rendering. |
| `object` | Find a component by base class (script aliases, manager). |
| `script_manager` | New callback routes. |
| `src/net` | Spec 46. |

No bison or wish change.

## 17. Testing

`debug_step(dt)` on `gameplay_manager`; injected intents. State transitions and
priorities; movement against walls; jumping a gap and falling short; ability
costs, cooldowns, combos, cancels; damage rules; each enemy's decision loop;
animation fallbacks; host and client over loopback with latency and loss;
screenshots of a jump with shadow on both backends.
