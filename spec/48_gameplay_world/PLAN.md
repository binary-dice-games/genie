# 48_gameplay_world — implementation plan

Design: [DESIGN.md](DESIGN.md). Follow the steps in order, update this plan
before diverging, and tag each step with its result when done. Every step ends
with its tests passing, adds its Create templates and gizmos, and documents
its components in `docs/gameplay.md`.

Starts after
[47_gameplay_characters](../47_gameplay_characters/PLAN.md) is complete
(which includes [46_network_prediction](../46_network_prediction/PLAN.md)).
`SurfaceComponent` already exists from step 4 there.

## Step 1 — Wiring: actions, signals and player bindings

**Status: not started.**

**Goal:** world objects and HUDs can be connected without code (DESIGN 4, 7).

**Deliverables:** action kinds `Damage`, `Heal`, `GiveItem`, `Signal`,
`Teleport`, `Spawn`; `signal(source, on)` with `signals_required`; the
`player:<Component>.<field>` binding source; health, hearts, energy and
experience HUD templates.

**Tests:** each action; two sources opening one target; the binding follows
the local player across respawn and keeps the authored value when there is
none.

## Step 2 — Inventory, pickups and loot

**Status: not started.**

**Goal:** collect items and drop them (DESIGN 3).

**Deliverables:** `InventoryComponent`, `PickupComponent` with every effect,
`LootComponent`, `item:<key>` ability costs, equipping, events, item counter
HUD.

**Tests:** each effect; `requires_need`; full inventory; magnet; drop chances
with a seed; an arrow cost consumes arrows.

## Step 3 — Interactables, chests, switches and doors

**Status: not started.**

**Goal:** things to use (DESIGN 4).

**Deliverables:** `InteractableComponent` and prompt selection, the `Interact`
state, `ChestComponent`, `SwitchComponent`, `DoorComponent` with collider and
navigation updates.

**Tests:** nearest and facing choice; keys consumed; `once`; each switch
mode; an open door is walkable and pathable.

## Step 4 — Dialog, pushable, carryable and moving platforms

**Status: not started.**

**Goal:** the remaining interactions (DESIGN 4).

**Deliverables:** `DialogComponent` and its panel template, translated lines;
`PushableComponent`; `CarryableComponent`; `SurfaceComponent.moves_riders`.

**Tests:** line advance and control lock; grid push, blocked push, filling a
gap; lift and throw; a rider is carried across a gap.

## Step 5 — Game rules, spawn points and checkpoints

**Status: not started.**

**Goal:** players spawn, die and come back (DESIGN 6).

**Deliverables:** `GameRulesComponent`, `SpawnPointComponent`,
`CheckpointComponent`, lives, reset on death, game over actions.

**Tests:** placed player used for slot 0; prefab spawned otherwise; each
respawn mode; reset scope; game over at zero lives.

## Step 6 — Camera and rooms

**Status: not started.**

**Goal:** the camera follows and rooms behave like screens (DESIGN 5).

**Deliverables:** `CameraFollowComponent` with shake (used by ability
`camera_shake`), `RoomComponent` with transitions, music and ambient,
freezing of enemies outside occupied rooms, `reset_on_leave`.

**Tests:** dead zone, smoothing and bounds; pixel snap without jitter; scroll
locks control; frozen enemies do not step; screenshot mid-transition.

## Step 7 — Portals and carry-over

**Status: not started.**

**Goal:** travel between scenes keeping the character (DESIGN 5, 6).

**Deliverables:** `PortalComponent`; `carry_over` of stats, inventory and
abilities through the global tree; boss bar and loading handling.

**Tests:** arrival at the named point; values survive; a missing scene or
point logs and leaves the player where it was.

## Step 8 — Spawners and encounters

**Status: not started.**

**Goal:** waves and locked arenas (DESIGN 6).

**Deliverables:** `SpawnerComponent`, `EncounterComponent`, their events and
gizmos.

**Tests:** every `start` mode; `max_alive` and totals; wave order by clear and
timer; doors lock and unlock; player death resets an unfinished encounter.

## Step 9 — World persistence

**Status: not started.**

**Goal:** what was done stays done (DESIGN 8).

**Deliverables:** `persist` field and world-state entries in the global tree
for chests, once-interactables, pickups, doors, encounters and checkpoints.

**Tests:** state after scene reload, portal round trip, save and load, and a
new game.

## Step 10 — Multiplayer pass

**Status: not started.**

**Goal:** every component works with several players (DESIGN 8).

**Deliverables:** player spawn per peer, interaction as an input command
checked by the host, replicated world state, `AllPlayers` pickups, revive,
`gather_players`, per-app camera, prompts and dialog.

**Tests:** over loopback: two peers race for one pickup; late join sees opened
doors and chests; revive; portal with `all_players_required`.

## Step 11 — Demo and documentation

**Status: not started.**

**Goal:** one small game made only of these components.

**Deliverables:** the action demo of spec 47 step 14, extended with rooms, a key and
door, a chest, a dialog, an encounter and a boss; HUD templates finished;
`docs/gameplay.md`, `docs/demo_content.md` and README updated.

**Tests:** headless screenshot run on both backends; scripted playthrough from
spawn to boss defeat.

## Completion Criteria

- The demo is built with no script and plays offline and with two players.
- Collected, opened and cleared states survive travel and save/load.
- Every step's tests pass; documentation is current.
