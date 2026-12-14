# 48_gameplay_world — pickups, interactables, rooms, camera and spawners

Status: proposed. Implementation steps: [PLAN.md](PLAN.md).

Builds on [../47_gameplay_characters/DESIGN.md](../47_gameplay_characters/DESIGN.md)
(characters, stats, abilities, `gameplay_manager`),
[24](../24_prefabs/DESIGN.md) (prefabs), [39](../39_networking/DESIGN.md)
(multiplayer), [43](../43_persistence/DESIGN.md) (saving, global tree) and
[44](../44_game_ui/DESIGN.md) (action lists, value bindings).

## 1. Purpose and scope

The rest of a top-down action game without code: items, things to interact
with, rooms and camera, player spawning and enemy encounters. Same directory
(`src/gameplay/`), manager and `Gameplay` category as spec 47.

Not in scope: quests, shops and economy, branching dialogue, crafting,
procedural levels, a minimap.

## 2. Design goals

1. Wiring between objects uses the UI action lists, not code.
2. The host decides every pickup, opening and spawn.
3. Collected and opened things stay that way across rooms, scenes and saves.
4. Each component works alone.

## 3. Items

| Component | Fields |
|---|---|
| `PickupComponent` | `effect` (`Item`, `Heal`, `Energy`, `Experience`, `MaxHealth`, `MaxEnergy`, `UnlockAbility`, `AddAbility`), `item`, `amount`, `ability_id` or `ability`, `auto_collect`, `magnet_radius`, `radius`, `requires_need` (no hearts at full health), `lifetime`, `respawn_time`, `who` (`Collector`, `AllPlayers`), `on_collect` |
| `InventoryComponent` | `items`: list of `{key, count, icon, name}`; `capacity`; `max_stack`; `equipped` map of input action to ability id |
| `LootComponent` | `drops`: list of `{prefab, chance, min, max, weight}`; `mode` (`Each`, `PickOne`); `scatter_radius`; `on` (`Death`, `Open`, `Signal`) |

- An item is a prefab with a `PickupComponent`; there is no item asset type.
  `name` accepts `$$KEY` for translation.
- Inventory methods: `add(key, n)`, `remove`, `count`, `has`,
  `equip(action, ability_id)`. Events: `item_collected`, `inventory_changed`.
- A full inventory leaves the pickup in place. Ability costs `item:<key>`
  (spec 47 section 7) draw from here.
- Loot rolls use the session's seeded generator, on the host.

## 4. Interactables

`InteractableComponent` is the base: `prompt` (`$$KEY`), `action`
(`Interact`), `range`, `facing_required`, `requires_item`, `consume_item`,
`once`, `enabled`, `locked_message`, `on_interact`. The nearest usable one in
front of the player wins and shows the prompt.

| Component | Adds | Behaviour |
|---|---|---|
| `ChestComponent` | `open_animation` | Opens once, runs its `LootComponent`. |
| `DoorComponent` | `open`, `lock` (`None`, `Key`, `Signal`, `Encounter`), `open_animation`, `close_delay` | Removes its collider when open; updates navigation. |
| `SwitchComponent` | `mode` (`Lever`, `PressurePlate`, `OnHit`, `Timed`), `duration`, `weight_needed`, `on_activate`, `on_deactivate` | A signal source. |
| `DialogComponent` | `lines` (`$$KEY` list), `speaker`, `portrait`, `panel`, `lock_player`, `repeat_from` | NPCs and signs; advances on `action`. |
| `PushableComponent` | `grid_size` (0 = free), `push_delay`, `resets_on_leave` | Blocks; fills a `Gap` it is pushed into. |
| `CarryableComponent` | `lift_time`, `throw_distance`, `damage`, `break_on_land` | Pots and bombs; thrown as a lobbed projectile. |

- Breakable objects need no class: `StatsComponent` (faction `Neutral`) plus
  `LootComponent`.
- `SurfaceComponent` (spec 47 section 6.1): `surface`, `shape`, size,
  `surface_damage`, `moves_riders` (moving platforms over gaps).

**Signals.** A switch or enemy death is wired with the spec 44 action kinds
(`SetField`, `Call`, `SendEvent`, `SetActive`, `PlaySound`, `LoadScene`).
Targets with several sources set `signals_required`; `Call` of `signal(source,
on)` counts them, so two plates can open one door.

## 5. Rooms, camera and travel

| Component | Fields |
|---|---|
| `CameraFollowComponent` (beside `CameraComponent`) | `target` (path, or empty = local player), `dead_zone`, `smoothing`, `look_ahead`, `aim_bias`, `bounds` (`None`, `Rect`, `Room`), `frame_all_players`, `pixel_snap`; method `shake(strength, seconds)` |
| `RoomComponent` | `size`, `transition` (`None`, `Scroll`, `Fade`), `transition_time`, `reset_on_leave`, `music`, `ambient`, `on_enter`, `on_exit` |
| `PortalComponent` | `scene`, `spawn_point`, `trigger` (`Touch`, `Interact`), `fade_time`, `all_players_required`, `loading_scene` |
| `SpawnPointComponent` | `id`, `facing`, `player_slot` |
| `CheckpointComponent` | `activate` (`Touch`, `Interact`), `heals`, `saves`, `slot` |

- `Scroll` is the Zelda screen change: control is locked while the camera
  moves; only the local player's camera moves.
- Enemies outside every occupied room are frozen (not simulated), which also
  bounds AI cost. `reset_on_leave` respawns them.
- A portal to another scene moves the whole network session (spec 39 section
  10.4); each player appears at the named spawn point.

## 6. Game rules, spawners and encounters

`GameRulesComponent`, one per scene:

| Field | Default | Meaning |
|---|---|---|
| `player_prefab` | | Spawned for the local player and each joining peer. A player already placed in the scene is used for slot 0. |
| `respawn` | `Checkpoint` | `Checkpoint`, `SpawnPoint`, `InPlace`, `None`. |
| `respawn_delay`, `lives` | `2`, `0` | 0 = unlimited. |
| `reset_on_death` | `Room` | `None`, `Room`, `Scene`. |
| `revive_time` | `0` | Multiplayer: an ally revives a downed player. |
| `friendly_fire` | `false` | |
| `carry_over` | `true` | Keep stats, inventory and unlocked abilities across scenes through the global tree. |
| `on_game_over` | | Action list. |

`SpawnerComponent`: `prefab`, `count`, `max_alive`, `interval`, `area`,
`start` (`SceneStart`, `RoomEnter`, `Proximity`, `Signal`), `total_limit`,
`respawn_time`, `spawn_effect`, `telegraph_time`, `on_exhausted`.

`EncounterComponent`: `waves` (list of `{spawners, delay}`), `next_wave`
(`Cleared`, `Timer`), `lock_doors`, `start` (as above), `once`, `gather_players`
(pull stragglers inside before locking), `on_start`, `on_cleared`. Events:
`wave_started`, `encounter_cleared`.

## 7. UI

- A binding source `player:<Component>.<field>` resolves against the local
  player, so one HUD prefab works for every peer and survives respawns.
  A health bar binds `value` to `player:StatsComponent.health` and `max` to
  `player:StatsComponent.max_health`.
- New action kinds: `Damage`, `Heal`, `GiveItem`, `Signal`, `Teleport`,
  `Spawn`.
- HUD templates: health bar, hearts, energy, experience, item counter, boss
  bar, interact prompt, dialog panel.

## 8. Persistence and multiplayer

- Chests, `once` interactables, pickups without `respawn_time`, unlocked
  doors, cleared encounters and the active checkpoint have a `persist` field
  (default on). Their state is kept in the global tree keyed by scene path and
  object id, so it is saved with the game (spec 43) with no setup.
- The host runs every rule in this document; clients show replicated state
  (`open`, `active`, inventory, encounter wave).
- Interaction is an input command; the host checks range and requirements.
- Prompts, dialog boxes, camera and HUD are local to each app.
- Room transitions, dialog and prompts never pause the shared world.

## 9. Design decisions

- **D1. Reuse UI action lists** as the wiring system. Rejected: a second
  visual event system.
- **D2. Items are prefabs.** A baked item database can come later if games
  need one.
- **D3. World state lives in the global tree**, not in scene files, so
  authored scenes stay unchanged.
- **D4. Game rules are a component**, so each level can differ and no new
  project setting is needed.

## 10. Testing

Each component headless with `debug_step`; signal counting; state persisting
across a scene reload and a save/load; join spawning a player per peer; two
peers collecting one pickup (one wins); encounter lock and clear.

## 11. Integration boundaries

Changes `src/game_ui` (action kinds, `player:` binding), `src/persistence`
(world-state entries), `src/navigation` (doors as obstacles), the editor
(templates, room and area gizmos) and `projects/demo` (an action demo scene).
No bison or wish change.
