# Chess — Development Notes

A log of how the game was built, in order: the raw material of its tutorial.

## Before building: can a script find checkmate in time?

- **Goal:** checkmate means trying every reply, and a script callback is stopped
  after 20 ms. Settle this before designing around it.
- **Did:** wrote the rules as a plain Python module (a list of 64 characters, a
  table of rays for each piece) and ran it in genie, once inside one callback
  and once as a coroutine doing one piece per frame.
- **Check:** the number of possible move sequences (perft) equals the published
  values in five positions. The slowest known position, with 218 legal moves,
  takes 2.5 ms as a whole and 0.3 ms for its slowest piece (stand-alone
  PocketPy). In the engine both ways ran within the limits.
- **Learned:**
  - A coroutine gets a fresh time limit at every `yield`, so long work only
    needs to be cut into steps.
  - Scripts run in PocketPy, not Python: `str.isdigit()` and `str.isupper()`
    do not exist. Comparing characters (`c < 'a'`) works in both.

## Step 1: an empty project

- **Goal:** something the editor can open, with the shared folder mounted.
- **Did:** `genie --new_project=examples/chess`; in `genie.project` set `name`
  to `Chess` and added `"folders": ["../shared"]`.
- **In the editor:** the same command creates and opens the project. The
  manifest is a text file: edit it, then reopen the project.
- **Check:** the project opens and shows one empty scene, `main`.

## Step 2: the rules

- **Goal:** the part everything else depends on, finished and tested before
  there is anything to look at.
- **Did:** `assets/scripts/chess/rules.py`. `Position` is the board now;
  `legal_moves(position, square)` lists what a piece may do; `Game` adds what
  depends on the moves before: captured pieces, notation, repeated positions.
- **In the editor:** Assets panel, **+**, Script; or add the `.py` and its
  `.meta` to `assets/scripts/chess/` and rebuild the assets.
- **Script:** `after()` returns a new position and never changes the old one, so
  trying a move is: make it, see whether the own king is attacked, forget it.
  `is_attacked()` looks outward from one square instead of asking every enemy.
- **Check:** `tests/test_rules.py` runs in the engine's interpreter with
  `ctest -R ExampleChess`: known move counts, checkmate, every draw, en passant,
  castling, promotion and notation.
- **Learned:** default arguments must be literals in PocketPy:
  `def f(fen=START)` is a syntax error, so `Game` takes `fen=''` and uses
  `fen or START`. The editor refuses to save a script that does not compile,
  which shows such mistakes at once.

## Step 1b: does the network do what the design needs?

- **Goal:** know before building on it. Throwaway scripts, two apps on one
  computer.
- **Did:** a menu scene that calls `genie.multiplayer.host(port)` or
  `connect(address, port)`, and a game scene with a `NetworkComponent` and a
  `ServerBehaviour`. The joiner loads the host's scene by itself.
- **Check:** moves travelled both ways, and the host refused a move sent out of
  turn.

| Case | What the script sees |
|---|---|
| Host leaves | `session_ended`, reason `host_left` |
| Host is killed | `session_ended`, reason `timeout`, after 5 s |
| Nobody at the address | the same |
| Address is not one | `connect()` raises `RuntimeError` |
| Port already in use | `host()` raises `RuntimeError` |

- **Learned:** when a session ends, `ServerBehaviour`s start on the former
  joiner too, because offline every behaviour runs. The game scene must be
  left at once.

## Step 3: placeholder art and sound

- **Goal:** see the game before the real art exists, and settle the sizes the
  artist will need.
- **Did:** `tools/make_art.py` draws two piece sets, three boards, the
  markers and the interface, and synthesises the sounds. Four atlases
  (`pieces`, `boards`, `markers`, `ui`), each a folder of images and a `.meta`.
- **In the editor:** Assets panel, **+**, Atlas; drop the images in; set filter
  *nearest*. In the atlas inspector set the pivot of every piece to its foot,
  (16, 38), and the border of every interface frame to 3.
- **Learned:** the pivot decides where a piece stands. With it at the foot,
  drawing order (`YSort`) and the isometric view work with no further change.

## Step 4: the board, the pieces and the four views

- **Goal:** the start position from above and as a diorama, flat and in
  perspective.
- **Did:** `game.scene` with the layers Board, Markers, Pieces (sort mode
  `YSort`) and UI (`screen_space`, on). The board is one sprite with *Projection*
  `Flat`; a piece is `piece.prefab`, a sprite with `Upright`. `board.py` places
  the pieces; `view_control.py` moves the camera.
- **In the editor:** Hierarchy, **+** for each layer and object; Inspector, Add
  Component, Sprite; drag `piece` from the Assets panel to try it.
- **Script:** the four views are only camera fields: `view_pitch` (`Top` or
  `Isometric`), `view_direction`, `perspective` (0 or 0.24), and a zoom and
  position for each view, found by trying.
- **Check:** pictures of the four views on both renderers:
  [isometric](images/isometric.png), [from above in 3D](images/top-3d.png).
- **Learned:**
  - `Flat` and `Upright` are all that is needed for one set of images to work
    from every side.
  - A large dark sprite, *Table*, lies under the board: when this was made, the
    camera's `background_color` showed only with post effects on. It now always
    shows, so a plain colour needs no sprite.
  - Every scene needs an `Ambient` light, or its sprites are black.

## Step 5: selecting and moving

- **Goal:** a local game to checkmate.
- **Did:** the object *Match* with `match.py`, which owns the list of moves, and
  `table.py`, a plain module through which every other script reads the game.
  `board.py` turns clicks into squares and shows the markers.
- **Script:** `Match` announces what happened with `genie.publish`
  (`turn_changed`, `move_played`, `game_over`); nobody else changes the state.
- **Learned:**
  - Do not wait for the search for checkmate, which does one piece a frame: a
    fast player clicked before it ended and nothing happened. `moves_from`
    works out the clicked piece at once.
  - From above, use the square under the cursor: tall pieces cover the square
    behind them. In the isometric view a click on a piece means that piece.
  - A `vec2` field has `.x` and `.y`, not `[0]`. Methods of components take named
    arguments.

## Step 6: the interface during a game

- **Goal:** turn, history, captured pieces, promotion, menu.
- **Check:** a game of [30 moves](images/history.png), scrolled with the wheel.
- **Did:** a *Canvas* of 640 x 360 with one panel for each, one script on each
  panel. `button.prefab` is every button: its component has the
  pictures and sounds, and `button.py` publishes `clicked_<name>`.
- **In the editor:** Hierarchy, **+**, UI. The anchors of a panel say which edge
  of the screen it keeps to. The history is a scroll view with a scrollbar.
- **Learned:**
  - One event for each button name keeps the buttons free of any knowledge of
    the game, and a script can listen to buttons of any panel.
  - The widest text decides a column: `Qxa8=R+` needs more room than `e4`.
  - Objects are drawn in the order they were made. To change it, drag them in
    the Hierarchy or set `sibling_order`.

## Step 7: main menu and settings

- **Goal:** choices apply at once and survive a restart.
- **Did:** `menu.scene`; `settings_panel.prefab`, used by both scenes.
- **In the editor:** select a slider or checkbox and set its *Binding* to a
  settings key, such as `audio.music_volume`: it then reads, writes and saves
  the setting with no script.
- **Script:** board and piece names are settings too (`chess.board`), which
  `board.py` reads again whenever one changes.

## Step 8: the network game

- **Goal:** the same game between two computers.
- **Did:** a `NetworkComponent` on *Match*, and `match.py` as a
  `ServerBehaviour`: its `NetVar` holds the moves as text. The joiner asks for a
  move with `@genie.rpc`; the host checks sender, turn and rules, then adds it
  to the text, and both games follow the text.
- **Check:** `tests/play.py ... network` starts two games on one computer and
  plays with real clicks: moves both ways, checkmate on both, a rematch request,
  a player leaving.
- **Learned:**
  - Because the list of moves is the whole state, the network needed almost no
    code of its own, and a joiner is always up to date.

## Step 9: the result

- **Goal:** say who won and why, with a short animation.
- **Did:** `result.animation` with the clips `win` and `draw`. An
  `AnimationComponent` on *ResultStage* plays them; their tracks move *Winner*,
  *Loser*, *Crown* and *Title* by name.
- **In the editor:** Assets panel, **+**, Animation; Animation panel, pick
  *ResultStage*, add a track for each object and field, set the keys.
- **Check:** [the end of a won game](images/result.png).
- **Script:** one line, `animation.play('win')`, after choosing which king is the
  winner by changing two images.

## Step 10: sound

- **Did:** one object with an audio source and `sound.py`, which only maps events
  to sounds; two music loops that fade when the scene changes.
- **Learned:** because `Match` already announces everything, sound needed no
  change in any other script.
- **Check:** by ear, and for long enough. We wrote this step without a sound card
  and noticed much later that there was no music at all (see "Engine gaps").

## Step 11: the real art, and a board of tiles

- **Goal:** the pack's boards, pieces and markers in place of the placeholders.
- **Did:** `tools/import_art.py` copies what the game uses out of the pack: 8 of
  its 110 boards and 16 of its 100 sets. Each board became an atlas and a
  tileset, and *Board* a tilemap with three more under it: *Frame*,
  *Coordinates*, *CoordinatesBlack*.
- **In the editor:** put the tiles in a folder under `assets/textures`, with an
  atlas `.meta`, and list their names as `loose` in a tileset `.meta`. Hierarchy, **+**, Tilemap; choose the *Tileset*;
  the scene's *Cell Size* is 32, the size of a tile. Pick `light` in the tile
  palette and paint every other cell of an 8 x 8 square, then `dark` in the
  rest. The frame is a second map, one cell larger on every side; the coordinates
  a third, on top.
- **Script:** `board.py` sets `tileset` on the four maps and the same cells show
  another board.
- **Check:** the [eight boards](images/11_boards.png), and
  [a game](images/11_board.png).
- **Learned:**
  - Look at each tile before placing it: the band of the frame is on one side of
    its tile, the side that touches the squares. Two attempts put it half a tile
    off, once with a finer grid to make up for it. When a tile seems not to fit
    the grid, the tile is in the wrong cell.
  - Give the tiles of every variant the same names: maps then work with all of
    them.
  - A map remembers a tile by its place in the tileset, its group included.
    Taking the tiles out of their groups emptied the maps, and they had to be
    painted again: settle the groups before painting.
  - Seen from black's side the coordinates are upside down, so there is a second
    map for black, with *Flip X* and *Flip Y* on, and one of the two shows.
  - A 64 x 64 image drawn 32 units wide has one image pixel for each screen
    pixel in the 2x view.

## Step 12: choosing from a grid, credits

- **Did:** `picker_panel.prefab`: eight buttons, two arrows and Back. One panel
  serves boards, pieces and markers; `picker.py` fills the buttons from the lists
  in `looks.py`. In the settings each choice is a button with its picture. The
  addresses in the credits open the browser.
- **In the editor:** make one button with a picture and a text on it, duplicate
  it seven times, name them `Pick0` to `Pick7`; drag the panel into the Assets
  panel to make the prefab, then the prefab into the other scene. For a link give
  the text object a Button component and the script `link.py`, and make its
  rectangle as wide as the words, because all of it is clickable.
- **Learned:**
  - The pictures are made beforehand, all of one size: the grid then needs no
    code for its three kinds of content.
  - A saved choice may name something the game no longer has: `looks.chosen()`
    falls back to the first.

## Step 13: mouse cursors

- **Did:** three cursors in `assets/cursors`: arrow, hand and an hourglass of
  eight frames. `pointer.py` sets one with `genie.cursor.set()`.
- **In the editor:** a folder of images and a `.meta` with the toolchain
  `cursor`; the *hotspot* is the pixel that points. See
  [the guide](../../../docs/cursors.md).
- **Learned:**
  - Ask what is under the mouse in one place. Buttons and pieces only report that
    the mouse came or went; `pointer.py` decides.
  - `on_pointer_enter` is for objects of the world. A button of the interface gets
    `on_ui_state_changed`, with `Hover` or `Pressed`. We used the first for both,
    and saw it only when screenshots began to show the cursor (step 17).
  - `pointer.py` is the script of an object, and other scripts import it. Both are
    the same module, so what `enter()` writes, the object's `on_tick` reads.

## Step 14: a computer opponent

- **Goal:** single player, without the picture stopping while it thinks.
- **Did:** the chess engine [Sunfish](https://github.com/thomasahle/sunfish) as a
  script of its own, and `computer.py` between it and the game. Its search is
  already a generator; it now also pauses at every position, and a coroutine
  takes as many of those steps as fit in each frame.
- **Script:** the computer proposes a move as a player does, so `match.py` only
  learned that one side is not at the mouse.
- **Learned:**
  - PocketPy is not CPython: named tuples, `str.swapcase` and some generator
    expressions had to go. `tests/test_computer.py` plays random games to prove
    that the port and our rules still agree on every legal move.
  - A script should take 20 ms at a time; the game is jerky if it takes longer.
    (It was stopped for good then. The engine now stops only endless loops.)
    The search goes on while `genie.time.left` is more than 10 ms, not for a
    number of steps: the same code then suits a fast and a slow computer.
  - Look at the license of code you borrow. Sunfish is under the GPLv3, and so is
    a game that ships it.

## Step 15: an old monitor

- **Did:** copied the CRT effect and its arcade preset from the demo project's
  `postfx` folder to ours, and added the preset to the camera of each scene.
- **In the editor:** drag `crt_arcade` from the Assets panel onto **Add Effect**
  of the camera.
- **Learned:** an effect that bends the picture moves the buttons away from where
  the system's mouse cursor points. So the copy had no *Curvature* until step 17.
  It has as many *Scanlines* as the art has pixels.

## Step 16: shadows

- **Did:** the even ambient light became a directional one, and the pieces cast
  shadows on the board.
- **In the editor:** select *Light*; *Light Type* Directional, *Elevation* 38,
  *Intensity* 1.62, *Cast Shadows* on, *Shadow Strength* 0.55, *Shadow Softness*
  1; rotate it to -63 degrees. Open `piece.prefab`; in the Sprite Component turn
  on *Cast Shadows*.
- **Script:** `view_control.py` turns the light by half a circle when black sits
  in front.
- **Check:** [a game](images/16_shadows.png), from both sides and in both views.
- **Learned:**
  - A low light needs more *Intensity*: the floor gets the sine of the
    *Elevation*, and 1 / sin 38 is 1.62.
  - Light from behind leaves a standing sprite black. Seen from black's side
    every piece was.
  - A shadow starts at the pivot. Ours was 15 pixels above the foot, to have the
    pieces low in their squares, so the shadows came out of the middle of the
    pieces. *Floor Pivot* did not help: it is a point of the ground, which turns
    with the board. With the pivot at the foot every view is right, and from
    above the pieces stand higher in their squares.
  - The isometric view turns the board by 45 degrees, so one direction has to
    suit both views. The first one hid the shadows behind the pieces.

## Step 17: curved glass

- **Did:** gave the CRT effect back its *Curvature*, 0.03, and let the engine draw
  the mouse cursor into the picture instead of the system over it. The effect
  then bends the cursor and the button below it alike.
- **In the editor:** set `curvature` in `postfx/crt_arcade.preset.json`. In
  `genie.project`, add `"cursor": {"mode": "Sprite"}` to `"settings"`, next to
  `"video"`. A script can do it too: `genie.cursor.mode = 'Sprite'`.
- **Check:** [the mouse on a button in the corner](images/17_curved_screen.png). It
  is at (1250, 34), about 30 pixels from where the cursor shows, and the
  button lights up.
- **Learned:** nothing else changed. No script and no click knows about the glass.

## Step 18: a real board behind the menu

- **Goal:** the menu's floor was one drawn picture with an invented perspective,
  and its squares did not line up. Use the game's own board.
- **Did:** two tilemaps in the menu's *Background* layer, as in `game.scene`: 8 x 8
  squares and the ring of the frame, with the tileset *Obsidian Veins*. The kings
  left the user interface for a layer *Pieces* (`YSort`) and stand on squares,
  with shadows.
- **In the editor:** paint the board as in step 11. On the camera, set
  *Perspective* to 0.6 and *Orthographic Size* to 90, and move it to y = -85, so
  that the far edge of the board is below the title. Give both tilemaps the
  *Color* (0.5, 0.46, 0.56): a dark board leaves the buttons readable.
- **Check:** [the menu](images/18_menu.png).
- **Learned:** a picture that imitates what the engine can do looks wrong next to
  the real thing. The perspective of the camera costs one field.

## Step 19: a phone

- **Goal:** the game in a phone's browser. Clicks were already taps; the buttons were too
  small for a finger, the menu had two entries that cannot work there, and the CRT effect showed large rings.
- **Did:** `"platforms"` in `genie.project`: `mobile` fills the screen, `touch` has no cursor.
  `phone.py` on both *Canvas* objects moves and enlarges the buttons; `view_control.py` has a
  second set of camera sizes; `main_menu.py` hides *Host Game* and *Join Game* in a browser.
- **The rings (moire):** 360 scanlines on a picture about 390 pixels high, bent by the glass, beat
  with the pixels. In `postfx/crt_main.post.glsl` lines and mask now repeat after a whole number
  of pixels of the output (`pp_output_size`) and stay straight, and below 720 pixels of height
  they fade into their average, so the brightness stays.
- **In the editor:** start the game with `--platform=browser,mobile`; the mouse is then the finger.
- **Check:** `tests/play.py ... touch`; pictures of the effect at 874 x 393, 1280 x 720 and
  1920 x 1080. On a real phone: open.
- **Learned:** a pattern finer than two pixels cannot be drawn, only its average can.

## Playing it without hands

`tests/play.py` clicks through whole games by the MCP tool `send_input` and
reads the texts on the screen: checkmate, stalemate, the computer, network,
settings that survive a restart. It runs with `ctest -R example_chess`.

## A loading screen

So that no scene shows itself half loaded, the engine now waits until all of it is there, and shows the scene named by
the setting `loading.scene` meanwhile ([docs](../../../docs/loading.md#the-projects-loading-screen)).

By hand: *New Scene* `loading` with one layer `Screen`. In it a Camera with *Orthographic Size* 120 and the violet of the menu as its *Background
Color*, and a Text `Loading` with *Font* `fonts/GenieSpritePx.ttf` and *Font Size* 10. Save it as `scenes/loading.scene`, and add
`"loading": {"scene": "scenes/loading.scene"}` to `"settings"` in `genie.project`. No script: a load takes a second or two.

## Engine gaps

What the engine lacks or gets wrong, found while building this game. The rule not
to work around them came after step 15.

### Waiting for the user's decision

See the gaps 18 to 20 in the [notes of Billiards](../../billiards/docs/NOTES.md#engine-gaps), found
while preparing both games for phones.

### Changed in the engine without asking first

Bugs fixed before the rule; the user can still decide otherwise.

| Bug | Fix |
|---|---|
| A coroutine that started another one could crash the game | The list of running coroutines may change while it is walked |
| `instantiate_prefab` left `sibling_order` at 0: the new object was behind the others | It goes last, as with `create_object` |
| A script that set a tilemap's `tileset` still saw the old tiles | The old tileset is dropped |

### Decided and done

| Gap | Decision |
|---|---|
| Music that goes on: `play_music()` and `crossfade_to()` played a track once, so the menu was silent after 20 seconds and the game after 26 | Changed: music repeats, and `loop=False` plays a track once |
| MCP could change a scene's layers, not add one | Added: `create_layer`, `delete_layer`. The menu's kings have a layer of their own |
| No music and no button sounds: scripts and widgets could only play a sound that something else had loaded, and nothing said so | Fixed: they load it, and the log names one that cannot be played |
| A script's 20 ms count the time other programs take too. With every core busy, the computer player was once stopped in the middle of a step of under 1 ms | Changed later: the 20 ms are for the pace, and only a script that runs for 2 s is stopped. `computer.py` ends its part of a frame with 10 ms to spare |
| A script that was attached to an object and imported by another one existed twice, each with its own variables. The buttons and pieces told one copy of `pointer.py` where the mouse is, the object read the other, and the hand never showed | Changed: a script file is loaded once, however it is used |
| Under a CRT effect with curved glass, the mouse cursor pointed beside what a click hit | Added: `genie.cursor.mode`. With `Sprite` the engine draws the cursor into the picture, and the effect bends it too |
| `set_play_state` `play` over MCP started nothing while an editor without a display was idle | Fixed |
| A `NetVar` over about 1,200 bytes was never sent to the joiner, without any warning | Fixed |
| `session_ended` never reached scripts when the session ended by timeout | Fixed |
| Assets that failed to bake when a project opened were not in `get_log` | Fixed |
| A script that ran out of time inside a `try` hung the game | Fixed |
| Player input could not be sent through MCP | Added: `send_input`, `send_action` |
| `create_object` over MCP left `sibling_order` at 0 | Fixed |
| MCP could not set nested fields (`slots`, `params`) or data bindings | Fixed |
| The camera's `background_color` showed only with post effects | Fixed |
| `genie.multiplayer.host()` took longer than a script's 20 ms | Fixed |
| Player settings were saved in the project's `resources/`, not in the user's folder | Fixed |
| On a busy computer a script could run out of its 20 ms while loading | Fixed: loading has its own limit |
| A script ended for good when it used up its 20 ms, and could not ask how much was left | Added: `genie.time.left`. The project's raised limits are gone |
| `on_disable` could not use `self.object` when the host moved the joined player to another scene | Fixed: the old scene stays until its scripts had their last calls |
| Scripts could not open a web address | Added: `genie.open_url()`. The addresses in the credits are links |
| MCP listed only groups of tiles, so every tile had a group of its own | `get_asset` lists the tiles, `paint_tiles` takes a name. The groups are gone |
| The running editor kept the old tiles of an edited tileset | `build_packages` reloads what it baked |
| No MCP tool set the fields of a scene | Added: `set_scene` |
| MCP did not tell whether a panel is open | `get_object` returns `panel_open`; `tests/play.py` waits for it |
| Scene and prefab files were full of default values: `game.scene` had 26,800 lines | Added: only values that differ from the default are written, and numbers share a line. It has 10,300 |
| The letters and numbers sit 7 or 8 pixels from the middle of their tile, and tiles have no offset | Not a gap: a tile image is made the way it should show. `tools/import_art.py` puts the drawing in its place |
| Pieces that stand lower in their square seen from above | Not a gap: the pivot of the image is the point on the ground, and it is at the foot |
