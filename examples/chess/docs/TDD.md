# Chess — Technical Design Document

How [GDD.md](GDD.md) is built with the editor and scripts alone. Status:
**approved**.

## 1. Overview

The rules are a plain Python module that knows nothing about the scene. One
`Match` script holds the state, checks moves and announces them; everything on
screen (pieces, markers, history, captured pieces) only shows that state.

**The list of moves is the state.** A game is the string of its moves
(`e2e4 e7e5 g1f3`); replaying it gives the position, the history, the captured
pieces and the result. So local and network games run the same code, and a
player who joins needs only that string.

Engine guides: [scripting](../../../docs/scripting.md),
[networking](../../../docs/networking.md), [game UI](../../../docs/game_ui.md),
[views](../../../docs/perspective.md), [animation](../../../docs/animation.md).

## 2. Project settings

- 1280 x 720; one world unit is one art pixel, shown at 2x.
- 32-unit squares: a board of 256 x 256.
- No physics. Default port 27015. One startup package.
- `net.max_peers` 2.
- The art's names and which of the pack's sets are in: `tools/import_art.py` and
  `scripts/chess/looks.py`.
- `"platforms"`: a phone fills its screen (`video.fit` `expand`), and a touch screen has no
  cursor ([platforms](../../../docs/platforms.md)).
- `"folders": ["../shared"]`, empty of chess assets: this is the first game.

## 3. Scenes and layers

| Scene | Purpose | Layers, back to front |
|---|---|---|
| `loading.scene` | Shown until the next scene is loaded (setting `loading.scene`) | Screen (camera, one word) |
| `menu.scene` | Main menu, single player, join, settings, credits | Background (a board of tiles; camera with *Perspective* 0.6), Pieces (four kings, `YSort`), UI (screen space, `Index`) |
| `game.scene` | Board, in-game UI, result | Board, Markers (`Flat` sprites), Pieces (`YSort`), UI (screen space, `Index`) |

Every scene has a directional light: sprites are black without a light.

## 4. Objects and prefabs

| Object / prefab | Components | Scripts |
|---|---|---|
| `piece.prefab` | Pose, Sprite (`Upright`), pivot at the feet | `Piece` |
| Board | Tilemap: the squares, which take the clicks. Children with a Tilemap each: `Frame`, `Coordinates`, `CoordinatesBlack` | `Board` |
| Table | A large dark `Flat` sprite around the board | |
| `marker.prefab` | Pose, Sprite (`Flat`) | |
| Main Camera | Camera | `ViewControl` |
| Match | NetworkComponent (`Server`) | `Match` |
| Computer | | `Computer` |
| Pointer | | `Pointer`, in both scenes |
| `button.prefab` | UI rect, button, sprite, text | `Button` |
| `settings_panel.prefab` | UI panel, used by both scenes | `SettingsPanel` |
| `picker_panel.prefab` | UI panel with a grid of eight buttons, used by both scenes | `Picker` |
| Captured, History, Result, Promotion, Menu | UI panels and layouts | one script each |

## 5. Scripts

| Script | Responsibility |
|---|---|
| `chess/rules.py` | Position, legal moves, check, results, notation. No genie imports |
| `session.py`, `table.py` | Modules without a behaviour: how the game was started; the match as every script reads it |
| `match.py` | State, turn order, validation, network calls, start and rematch |
| `board.py` | Clicks to squares, selection, markers |
| `looks.py` | What can be chosen (boards, pieces, markers) and the images that follow |
| `computer.py` | Gives the position to Sunfish, a little time each frame, and proposes its move |
| `sunfish/sunfish.py` | The chess engine (GPLv3, see its folder). No genie imports |
| `pointer.py` | Which mouse cursor shows |
| `piece.py` | Slide, hop, capture and promotion of one piece |
| `view_control.py` | Camera view, 2D/3D, turning the board; closer on a phone |
| `phone.py` | Phones: larger buttons and windows, the bar's buttons beside the board |
| `history.py`, `captured.py`, `result.py`, `promotion.py` | One panel each |
| `status.py`, `game_menu.py` | The line at the top; the menu during a game |
| `main_menu.py` | Main menu with the single player, join and credits screens |
| `settings_panel.py`, `picker.py` | The settings; the grid of boards, pieces or markers |
| `button.py` | Publishes `clicked_<name>`; the sounds are fields of the button component |
| `link.py` | A button whose text is a web address, which it opens |
| `sound.py` | Which sound for which event |

`Match` publishes `new_game`, `turn_changed`, `moves_found`, `votes_changed` and
`game_over` with `genie.publish`; the others subscribe and never change the
state.

**Clicks.** `on_click` of a piece hits its visible pixels, and its board square
is known. For empty squares the click's ground point gives the square. Both are
exact in every view, so there is no code per view.

**Finding the legal moves.** After each move a coroutine works out the legal
moves of the side to move, one piece per frame (`yield genie.next_frame()`),
and `Match` then knows whether it is mate, a draw or play goes on. Each step of
a coroutine has its own time limit, so the script API needs no change. In a
prototype the whole position took 2.5 ms at worst (218 legal moves) and one
piece 0.3 ms; spreading it keeps slower machines and the browser safe. The
opponent can select a piece at once: its moves are worked out on demand.

**The board** is made of tiles of 32 x 32 on the scene's grid of 32 x 32: the
8 x 8 squares, light and dark in turn, and the frame around them, a ring of
10 x 10. There is a tileset for each of the eight boards, all with the same image
names (`light`, `dark`, `frame_top`, `mark-a`, ...). A tile's id comes from its
name, so the same painted maps work with every tileset, and changing the look is
one field of each map.

**The light** is one directional light, 38 degrees high, from the player's right.
The pieces cast shadows and the board receives them. A piece with the light
behind it would be dark, so `view_control.py` turns the light with the board.

**The computer** is Sunfish. Its search is a generator that stops at every
position; `computer.py` asks it for steps until only half of a script's 20 ms is
left (`genie.time.left`), and goes on in the next frame, until the level's depth
or time is reached. It waits for
`moves_found`, so the rules' own search is never in the way, and then proposes
its move to `Match` like a player.

| Level | Moves ahead | At most |
|---|---|---|
| Easy | 1, and one in four at random | 1 s |
| Normal | 2 | 4 s |
| Hard | 5 | 10 s |

**Views.** Top/Isometric sets the camera's `view_pitch`; 2D/3D sets its
`perspective` to 0 or 0.24; turning the board sets `view_direction` to
`North` or `South`. Zoom is set for each combination.

**The screen** looks like an arcade monitor: both cameras have the effect
`postfx/crt_arcade.postfx`, copied from the engine's demo project. It draws one
scanline for each pixel of the art. Its glass is curved, so the project's
`cursor.mode` is `Sprite`: the engine draws the mouse cursor into the picture,
where it bends together with the buttons it points at.

**Settings.** `genie.settings` stores them; volumes and fullscreen are bound to
the engine's own keys.

## 6. Network

| Step | Host | Client |
|---|---|---|
| Start | loads `game.scene`, calls `genie.multiplayer.host` | calls `connect` from the menu; the engine loads the host's scene |
| Move | checks and appends it to the move string (NetVars) | sends it with `@genie.rpc`; the host checks sender, turn and rules |
| Leave | `peer_left`: the opponent forfeits | `session_ended`: back to the menu with the reason |

- `Match` has two parts: a `ServerBehaviour` that owns the NetVars, and a
  `Behaviour` on every app that turns changes into events.
- One `NetVar` holds the moves of the game, another the rematch votes.
- A client's piece waits for the host's answer before it moves, so the two
  boards never disagree. A third player is turned away.

## 7. Input, animation, audio

- **Input:** clicks on objects and on the UI; no input map is needed.
- **Animation:** `result.animation` holds `win` and `draw`, the kings'
  images set by the script, played by an `AnimationComponent` on the result panel. Pieces move with script
  coroutines, since their targets change.
- **Audio:** effects and two music loops, with cross-fades between scenes.

## 8. Risks and engine gaps

Checked first, in this order. A gap goes to the user, not into the engine.

| Risk | Check |
|---|---|
| ~~Finding checkmate must fit the 20 ms script limit~~ | Solved, see "Finding the legal moves" |
| PocketPy differs from Python (no `str.isdigit` or `isupper`, default arguments must be literals) | Test the rules in the engine, not only in Python |
| ~~Joining from a menu, and its failures~~ | Works: `connect()` or `host()` raises at once for a bad address or a port in use; a silent address gives up after 5 s |
| ~~Host's address: scripts have no way to read it~~ | None found: the host screen explains how to find it |
| ~~A long game may exceed a text NetVar~~ | It did; the engine now sends large values |
| Sunfish is under the GPLv3, the engine under the MIT license | A game that ships `scripts/sunfish` must follow the GPL; the folder says so and can be left out |
| Art drawn from one angle may look wrong in another view | One piece in all four views, before drawing the rest |
| ~~MCP cannot send clicks~~ | It can now (`send_input`); the user still judges the feel |
| No encryption, no connection through routers | State it: local network or an open port |

## 9. Build order

| # | Step | Result to check | Status |
|---|---|---|---|
| 1 | Project, risks of section 8 | Each answered in the notes | done, except the art in all views |
| 2 | Rules | Known move counts (perft) and end positions pass | done |
| 3 | Board, pieces, camera | Start position in all four views | done |
| 4 | Selecting and moving | A local game to checkmate | done |
| 5 | Game UI | History, captured pieces, turn, promotion | done |
| 6 | Main menu, settings | Choices apply at once and are kept | done |
| 7 | Network | A whole game between two apps | done |
| 8 | Result screen, animation | Each result shows correctly | done |
| 9 | Sound and music | Every event is heard | done |
| 11 | The real art: board of tiles, pieces, markers | As the art guide shows | done |
| 12 | Pickers in the settings, credits | Every option can be chosen | done |
| 13 | Mouse cursors | Arrow, hand, hourglass | done; the hand waits for the engine ([NOTES](NOTES.md)) |
| 14 | Computer opponent | Its first moves with white; whole games not played yet | done |
| 17 | Curved glass | The cursor bends with the picture | done |
| 10 | Polish, packaged build | The checklist of the GDD | done |

## 10. Testing

- **Rules:** move counts from published perft positions, and one position for
  each special move and result, run in the engine's own interpreter.
- **The computer:** `tests/test_computer.py` plays random games and checks that
  Sunfish and our rules find the same moves; `tests/test_sunfish.py` lets it think
  in the engine's own interpreter.
- **Whole games:** `tests/play.py` clicks through a checkmate, a stalemate, a game
  against the computer, a start on a phone and a network game between two apps, in `ctest` (`example_chess_*`).
- **By eye:** screenshots of the four views on both renderers.
- **By hand:** sound and pace, by the user.
