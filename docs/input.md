# Input

A game asks for **actions** ("Throw", "Move"), not for keys. An **input map** says which
keys, buttons and sticks make them. Design: [spec/12_input/DESIGN.md](../spec/12_input/DESIGN.md).

## Input maps

A `.json` or `.yaml` file with the `input_map` importer; list the baked `.inputmap` files in
the project's `input_maps` setting to load them at the start.

```json
{"action_maps": [{"name": "Player", "actions": [
  {"name": "Move", "kind": "axis2d", "channels": ["player_move"], "bindings": [
    {"device": "keyboard", "control": "w", "axis_role": "negative_y", "scheme": "left"},
    {"device": "gamepad", "control": "left_stick_x", "axis_role": "x"}]},
  {"name": "Throw", "kind": "button", "channels": ["player_throw"], "bindings": [
    {"device": "keyboard", "control": "space", "scheme": "left"},
    {"device": "gamepad", "control": "button_south"}]}]}]}
```

`kind` is `button`, `axis1d`, `axis2d` or `gesture`. A map works once it is enabled:

```python
genie.input.enable_action_map('Player')
genie.input.action_pressed('Throw')       # or action_value, action_value2d
self.subscribe('player_throw', self.on_throw)
```

What the events hold is in [scripting.md](scripting.md#events-by-channel).

## Local players

Without players every device presses the same actions: one player can use the keyboard and a
gamepad at will. For several people at one screen, give each device to a **player**:

```python
def on_start(self):
    self.subscribe('player_joined', self.on_join)
    self.subscribe('player_throw', self.on_throw)
    genie.input.allow_joining('Player/Throw', 4)   # press Throw to join, up to four

def on_join(self, event):
    self.spawn_hero(event['params']['player'], event['params']['device'])

def on_throw(self, event):
    if event['params']['pressed']:
        self.heroes[event['params']['player']].throw()

def on_tick(self, dt):
    move = genie.input.action_value2d('Move', 2)   # of player 2; without a number, of any device
```

| `genie.input` | |
|---|---|
| `allow_joining(action, max_players=8)`, `stop_joining()` | A device without a player that presses this button gets one. That press only joins; letting go is told as usual, with `pressed` false. |
| `add_player(device)` | The same by hand. Returns the player's number, from 1, or 0 if it cannot. |
| `remove_player(player)` | Its number is free for the next one. |
| `player_device(player)` | `''` if there is no such player. |
| `gamepad_connected(gamepad)` | `gamepad`: from 1. |

| Device | |
|---|---|
| `gamepad1` to `gamepad8` | A gamepad keeps its number while it is plugged in; a new one takes the lowest free. |
| `keyboard` | With the mouse. |
| `keyboard/<scheme>` | Only the bindings with this `scheme`, so that two people share a keyboard. |
| `touch` | The touch screen, its on-screen controls and gestures. |

- Events of actions carry `player`. 0 is a device without a player: with players on
  `keyboard/left` and `keyboard/right`, an `escape` binding without a scheme is player 0's.
- Channels `player_joined`, `player_left`, `gamepad_connected` and `gamepad_disconnected`
  carry `player` and `device`.
- A player stays when its gamepad is unplugged, its actions released, and goes on when a
  gamepad gets that number again. Pause the game on `gamepad_disconnected` if its `player` is not 0.
- The game's UI listens to every device.
- Players outlive a change of scene. Stop in the editor removes them.

MCP's `send_input` plays several gamepads without having one: [mcp.md](mcp.md).
