# Billiards — Development Notes

A log of how the game was built, in order: the raw material of its tutorial.

## Before building: is the engine's physics exact enough?

- **Goal:** in billiards the direction of a ball is the whole game, and the preview
  promises it. Settle this before designing around it.
- **Did:** a small C program with the engine's version of Box2D and genie's values (4
  sub-steps, the defaults of the world) and no genie. A ball rolls at another one that
  rests, off centre by a quarter, half and 80 % of a ball, from 40 slightly different
  distances; compared is the direction of the ball hit with the one geometry gives.
- **Check:** the worst error in degrees. Balls 2 units wide; in brackets, how many of
  120 shots went through the other ball.

| Ball widths a second | 60 steps/s | 240 | 960 | 1920 |
|---|---|---|---|---|
| 10, a soft shot | 7.3 | 1.0 | 0.7 | 0.7 |
| 35, a normal shot | 34 | 6.2 | 0.9 | 0.7 |
| 70, a hard shot | 68 (36) | 15 | 2.6 | 0.9 |
| 100, a break | 73 (62) | 23 | 4.1 | 1.7 |

  The same with balls 4 units wide:

| Ball widths a second | 240 steps/s | 960 | 1920 | 3840 |
|---|---|---|---|---|
| 10 | 1.5 | 0.4 | 0.4 | 0.4 |
| 35 | 6.7 | 1.3 | 0.5 | 0.4 |
| 50 | 10 | 2.0 | 0.8 | 0.4 |
| 70 | 15 | 3.1 | 1.3 | 0.5 |
| 90 | 20 | 3.8 | 1.7 | 0.7 |

- **Learned:**
  - The physics looks where the balls are once a step. At 60 steps a second a ball of a
    normal shot moves more than half its width between two looks, so they are found deep
    inside each other and pushed apart in the wrong direction. What counts is the
    distance moved in a step.
  - Box2D's *bullet* flag, which genie does not offer, stops balls from passing through
    each other but is no cure for the direction. With it on the cue ball, fast shots
    become exact at 60 steps, but soft ones stay 7 degrees off. Between two bullets it
    does nothing.
  - More steps are cheap with 16 balls: a break takes Box2D 0.15 ms of each frame at 1920
    steps a second. What genie does around each step is not in that number.
  - Larger balls in world units are more exact, because Box2D's tolerance is a fixed
    0.02 units. But it also limits speed to 400 units a second: with 16 units a ball, a
    hard shot was cut to 25 ball widths a second. 4 units suit both.
  - **At 1920 steps the promise of 1 degree holds up to about 50 ball widths a second,**
    which is two thirds of the pull. At full strength it is 1.7, so the GDD allows 2. A
    rate of 3840 would hold 1 degree everywhere, if the engine can afford it.

## Before building: do cushions and balls bounce differently?

- **Did:** the same program: a ball with *Restitution* 0.95 against a wall with 0.75.
- **Check:** it came back with 95 % of its speed.
- **Learned:** Box2D takes the larger of the two values. With a function that takes the
  smaller one it was 75 %.

## Before building: the maths of a rolling ball

- **Did:** a few lines of Python with the formulas of the TDD, "The turning ball".
- **Check:** a mark on top of the ball moves with it to the right, down and along a
  diagonal, by the right amount; after one circumference it is on top again; and the
  shader's way back finds the mark where the script put it.
- **Learned:** with y pointing down the screen and z to the viewer the usual formulas
  hold without a change of sign, as long as script and shader use the same ones.

## Before building: does a simple model of the cloth give real spin?

- **Goal:** the user wants to choose where the cue hits and how high it is held.
  Box2D knows neither spin around a lying axis nor a cloth.
- **Did:** the formulas of the TDD, "Spin", in Python: a hit, a way of 5 ball widths, a full
  hit on another ball, and the way after it.
- **Check:** ball widths travelled after the hit, back is negative.

| Speed | Draw (-0.5) | Middle | Follow (+0.5) |
|---|---|---|---|
| 20 | 0 | 0.7 | 2 |
| 40 | -5 | 1.4 | 9 |
| 70 | -26 | 0.8 | 33 |

  A free ball at 30 ball widths a second, hit on the right:

| Angle of the cue | Ahead | To the right |
|---|---|---|
| 0 | 30.5 | 0 |
| 15 | 28.8 | 3.6 |
| 30 | 24.1 | 6.4 |
| 60 | 10.5 | 8.1 |
| 75 | 4.4 | 7.4 |

- **Learned:**
  - Draw, follow and swerve need no rules: they all come from the cloth rubbing on a ball
    whose spin does not fit its speed.
  - At 70 ball widths a second they are very strong. The numbers are for playing with: the
    rubbing of the cloth and the largest distance from the middle.

## Step 1: the project and placeholder art

- **Goal:** something the editor can open, with every picture and sound the art guide lists.
- **Did:** `genie --new_project=examples/billiards`. In `genie.project`: the name, the shared
  folder, `"physics": {"step_rate": 1920}`, the window's size, the input map and the mouse
  cursor. `tools/make_art.py` draws all pictures, with Pillow, and computes all sounds.
- **In the editor:** the same command creates and opens the project. The manifest is a text
  file: edit it, then open the project again.
- **Check:** the project opens and the assets bake without an error.
- **Learned:**
  - The baked name of a font comes from its `.meta`, not from the `.ttf`: it is
    `fonts/Karla.ttf`.
  - An atlas image is `<name>_color.png` in the atlas's folder. The balls' pictures are
    textures of their own, because the shader reads all of one.

## Step 2: the ball shader

- **Goal:** a ball that turns exactly, from a flat picture.
- **Did:** `shaders/ball.frag.glsl` with four parameters: `orientation`, `gloss`, `dim` (for
  pocketed balls) and the texture `ball_map`. `turning.py` holds the few functions for
  quaternions, `ball_skin.py` turns the ball each frame and hands the orientation over.
  `ball.prefab` has a Sprite with this shader.
- **In the editor:** Assets panel, **+**, Shader. Select the prefab; in its *Sprite* choose the
  shader in *Shader Name*. The parameters and the texture then show below it.
- **Script:** `sprite.shader_params.orientation = [x, y, z, w]`. A new list has to be
  assigned; changing one number of the old list does nothing.
- **Check:** pictures of a ball after a quarter turn in each direction and after a full turn.
- **Learned:**
  - The game showed grey squares where the editor showed balls: gap 8.
  - The sprite needs *Ground Orientation* `Flat`. A standing one is lit from the side, and
    half of each ball stayed dark. The light: *Directional*, rotation 135, elevation 40,
    intensity 1.3, and an *Ambient* one of 0.2.
  - The highlight belongs to the light and not to the ball, so the shader draws it after
    turning, at a fixed place. That alone makes the ball look round and polished.

## Step 3: table and physics

- **Goal:** a break that looks and feels right, and never loses a ball.
- **Did:** `game.scene`: the cloth, 6 cushions and 12 jaws (static boxes, tag `cushion`), 6
  pockets (triggers), 16 balls. `cloth.py` slows, slides and spins them.
- **In the editor:** for each cushion an object with a *Rigidbody*: *Body Type* `Static`,
  *Shape* `Box`, *Friction* 0, *Restitution* 0.75, and under *Tags* `cushion`. For a ball
  *Shape* `Circle`, *Radius* 2, *Friction* 0, *Restitution* 0.98, *Restitution Combine*
  `Minimum`, *Gravity Scale* 0, *Linear Friction* 16, *Fixed Rotation*.
- **Check:** 20 breaks at full strength: no ball left the table and all came to rest.
- **Learned:**
  - All 16 balls stand in the scene and are used again in each game. Creating and
    destroying them, as first planned, needs more code and gains nothing.
  - Three numbers from paper changed on the table, until a break spread the balls as we
    know it: a rolling ball loses 16 units a second, each second, instead of 32; balls keep
    98 % of the speed instead of 95; the gap in the rack is 0.1 units instead of 0.02.
  - `teleport()` does nothing before the body exists, which is at the first physics step. A
    ball put somewhere at the start also gets its *Pose* there.
  - `teleport` and the other methods took no positional arguments: gap 10.

## Step 4: aim, pull, shoot, spin

- **Goal:** the whole control with one mouse button.
- **Did:** `aim.py`, `cue.py`, `placement.py`; at the right a large cue ball with a red dot
  (`spot.py`) and an arc (`angle.py`). `billiards.json` has two actions, for the left and the
  right button.
- **In the editor:** Assets panel, **+**, Input Map: a map *Table* with the button actions
  `shoot` (mouse left) and `cancel` (mouse right).
- **Check:** real clicks sent with `send_input`: place, aim, pull, cancel, shoot. And the
  spin, in ball widths, after a full hit 5 widths away:

| Speed | Draw (-0.5) | Middle | Follow (+0.5) |
|---|---|---|---|
| 20 | 0.3 | 1.8 | 4.3 |
| 40 | -11.6 | 2.5 | 18.5 |
| 70 | -58.8 | 1.0 | 64.2 |

  A free ball at 30 ball widths a second, hit on the right, on an endless table:

| Angle of the cue | Ahead | To the right |
|---|---|---|
| 0 | 59.3 | 0 |
| 15 | 55.9 | 7.2 |
| 30 | 46.6 | 12.9 |
| 60 | 20 | 16.5 |
| 75 | 8.5 | 15.2 |

- **Learned:**
  - The order in which objects get `on_start` is not fixed. What others need at once is set
    in `on_create`.
  - The variables of a module live longer than a scene: `Match` sets those of `table.py`
    anew for each game.
  - `genie.camera.pointer_world()` returns a plain pair and no `vec2`, and `None` without a
    mouse; `pointer.place()` turns it into what the scripts want.
  - The names of an input event could not be read in a script: gap 12.

## Step 5: the preview

- **Goal:** lines that tell the truth.
- **Did:** `preview.py` moves an invisible ball with `cloth.py` and asks the engine's
  `circle_cast` what it touches. 60 sprites are the pieces of the lines.
- **Check:** `tests/play.py ... preview` shoots and compares the direction of the ball hit
  with the line. Direct shots: at most 0.4 degrees off below 0.8 of the pull, 1.3 at full
  strength. With side spin and a raised cue mostly 1.1, at worst 3.0. Over a cushion up to 3.
- **Learned:**
  - After a cushion the way is curved, because the spin no longer fits the speed. The first
    version drew a straight line, which missed.
  - Preview and ball must take the same steps. `step()` moves with the speed at the
    *middle* of a frame (`half_step`), so the result does not depend on the frame rate.
  - A cushion is reported one frame late. Until then the ball moves on without the spin's
    effect, so `ball.py` also corrects its place.
  - `hit.object_id` was always `None`: gap 9. Later `hit.object` was added: gap 11.

## Step 6: the rules

- **Goal:** all of 8-ball, without a scene.
- **Did:** `rules.py`: `Shot` is what happened, `Game.judge()` says what follows.
- **Check:** `tests/test_rules.py` has a case for each row of the GDD's section 4. It runs in
  genie's own interpreter (`tests/test_example_billiards.cpp`), not in Python.
- **Learned:** `match` is a reserved word in PocketPy. A script file may have the name, but
  nobody can `import` it, and no variable can be called so.

## Step 7: rules and table together

- **Goal:** a whole game.
- **Did:** `match.py` racks, waits until all balls rest, asks the rules and gives the table to
  the next player. It publishes what happened; every other script only listens.
- **Check:** a script that plays both sides with simple shots: whole games to the 8, with
  scratches, wrong balls and a win. Then with real clicks: `tests/play.py`.

![The break](images/07_break.png)

- **Learned:** a break of fewer than 4 balls to a cushion is a foul of its own. It happens
  easily with a soft shot, so the message must say why the rack is set again.

## Step 8: interface, menu, settings

- **Goal:** everything can be reached with the mouse.
- **Did:** a *Canvas* on the screen-space layer *UI* in both scenes; `button.prefab` and
  `settings_panel.prefab` are shared. A click publishes `clicked_<name>`, and whoever is
  concerned listens. The small balls of the trays and the large ones of the menu are balls
  with the same shader, without a body.
- **In the editor:** **Create > UI**: Canvas, Panel, Text, Button. For a panel *Open On Start*
  off, *Modal* on, and for the menu *Pause Game*. The sliders and the check box need no
  script: they are bound to `{{settings:audio.music_volume}}`, `{{settings:audio.sfx_volume}}`
  and `{{settings:video.fullscreen}}`.
- **Check:** a click on every button; settings that are still there after a restart.

![Main menu](images/08_menu.png)
![Settings](images/08_settings.png)

- **Learned:**
  - All large balls of the menu were an 8: the message with their number was lost, because
    it was sent in the frame that created them: gap 14.
  - The hand cursor stayed after *Back*: gap 15.

## Step 9: sound

- **Goal:** each event is heard, and louder when it is harder.
- **Did:** each ball has an *Audio Source* and plays its own clicks in `on_contact`, with the
  volume from `contact['speed']`. `sound.py` answers the events of the game and starts the
  music.
- **Check:** by script only: the events arrive and the sounds are played without an error.
  Nobody has listened to them yet.
- **Learned:** three games at once on one computer, and one had no sound: gap 16.

## Step 10: the result

- **Goal:** the 8 rolls in, the title lands, the trophy rises, confetti falls.
- **Did:** `result.animation`, one clip of 100 frames: positions of the ball and the title,
  size of the trophy, *Playing* of the particle emitter. `result.py` fills the texts and
  starts it.
- **In the editor:** add an *Animation* component to `ResultStage`, open the Animation panel,
  add the clip `win` and drag the objects below it as tracks.
- **Check:** pictures every half second.

![The result](images/10_result.png)

- **Learned:**
  - The ball's way is three times around itself, so that it ends with the number upright.
    `BallSkin` turns it because it moves; nothing about the turning is in the clip.
  - Particles in the interface are not scaled with the canvas: their size and speed count in
    units of the layer. The first confetti was as large as the trophy.
  - Confetti from one point looked like a fountain behind the trophy. It now falls from a line
    above the whole screen.
- **By hand:** select *Confetti*; *Shape* `Line`, drag its ends past the sides of the screen and
  the object above the top. *Gravity* and *Drag* make it fall slowly, *Spin* turns the paper,
  and with *Curve Time* `Life` the *Tint Curve* fades it out at the end.

## Playing on a phone

- **Goal:** the whole game with one finger, on a small and wide screen.
- **Did:** `"platforms"` in `genie.project`: `mobile` fills the screen, `touch` has no cursor.
  `touch.py` on *Cloth*, `power.py` and a *UI Slider* on *Strength*, `tools.py` on *Match*,
  `phone.py` on both *Canvas* objects. `angle.py` moved from the dot to the arc under it, which
  is what a player presses.
- **In the editor:** select *Strength*, **Add Component**, *UI Slider*; *Direction* BottomToTop,
  *Transition* None, *Interactable* off: the script turns it on for a touch screen. Start the game
  with `--platform=android`; the mouse is then the finger.
- **Check:** `tests/play.py ... touch`, and by hand on a real phone (open).
- **Learned:**
  - The old way was to aim by moving the mouse and to pull with the button held. A finger can
    do only one of them, so the pull needed a control of its own.
  - Aiming at the place under the finger hides the target. Turning the cue by the way of the
    finger lets it stay clear of it.
  - A quick tap is over before its click arrives: `action_pressed('Shoot')` is already false.

## Before the real art: does it hold together?

- **Did:** the tests with real clicks on both renderers; `--build` and a start of the built
  game; the time of the scripts (`get_performance_stats`).
- **Check:** all pass, with no error or warning in the log. Scripts take 4 ms a frame in a
  break. The heaviest is the preview of a curved shot while the mouse moves: 7.5 ms, at
  worst 12. Physics at 1920 steps a second takes 0.4 ms.
- **Not checked:** the frame rate on a real graphics card (this was built on a computer
  without one), how the game feels, and how it sounds. That needs a person.

## A loading screen

So that no scene shows itself half loaded, the engine now waits until all of it is there, and shows the scene named by
the setting `loading.scene` meanwhile ([docs](../../../docs/loading.md#the-projects-loading-screen)).

By hand: *New Scene* `loading` with one layer `Screen`. In it a Camera with *Orthographic Size* 120 and the dark green of the menu as its *Background
Color*, and a Text `Loading` with *Font* `fonts/Karla.ttf` and *Font Size* 12. Save it as `scenes/loading.scene`, and add
`"loading": {"scene": "scenes/loading.scene"}` to `"settings"` in `genie.project`. No script: a load takes a second or two.

## Engine gaps

What the engine lacked, found while designing. Not worked around: the user decided (see
[examples/CLAUDE.md](../../CLAUDE.md)). The numbers are those of the TDD's section 8, which
says what was added.

| # | The game needs | What the engine does | How it was found | User's decision |
|---|---|---|---|---|
| 1 | Exact, fast collisions | Fixed 60 physics steps a second, at most 5 a frame | Measured above; `kFixedTimeStep`, `kMaxStepsPerTick` in `src/physics/physics_manager.cpp` | Approved, done |
| 2 | Cushions softer than balls | The larger *Restitution* counts | Measured above | Approved, done |
| 3 | A cast as wide as a ball | Ray casts only | `src/physics`, spec/11 "Ray casting" | Approved, done |
| 4 | A pixel's place within its sprite, for the shader | `v_uv` is the place in the atlas page | `docs/examples.md`, `src/render/sprite_shader_prelude.cpp` | Approved, done |
| 5 | A constant loss of speed | *Linear Damping* only | `RigidbodyComponent`'s fields | Approved, done |
| 6 | How hard a collision was | The event has only the other object | `publish_contact_events()` | Approved, done |
| 7 | Moving a `Dynamic` body by script | Its position is overwritten | `sync_pre_step()`, `write_back()` | Approved, done |
| 8 | A shader on a sprite | It is drawn only if something else loaded the shader before. In the editor something always has; the game shows a grey square and logs nothing | Step 2, "The ball". `sprite_component::resolved_shader()` in `src/scene/sprite_component.cpp` asks `find()`, where images, fonts, sounds and tilesets ask `load()` | Approved, done: naming the shader in the sprite is enough |
| 9 | Which object a cast hit | `hit.object_id` is always `None` in a script | Step 5. `Ref.object_id` in `src/scripting/script_bridge.cpp` answered for scene objects only and hid the field of the result | Approved, done |
| 10 | `teleport(x, y)`, `set_linear_velocity(x, y)`, `apply_linear_impulse(x, y)` as `docs/scripting.md` shows them | `TypeError`: only `x=, y=` worked | Step 3. The methods did not declare `ScriptArgs` | Approved, done |
| 11 | From an object's id to the object | None; a script has to search for the object whose `.id` it is | `hit` of a cast has the id only. Not needed here (`table.ball_with()`), but a game with many kinds of things to hit would want `hit.object` | Approved, done: `hit.object` |
| 12 | The button of a mouse event | The names in `event['params']` were numbers | Step 4. `input_manager.cpp` and `input_config.cpp` did not register the names | Approved, done; the names are listed in `docs/scripting.md`, "Events by channel" |
| 13 | A clean log when playing in the editor | "will not ship" for files that do not exist in the project | `package_manager.cpp` warned about every name it could not find | Approved, done |
| 14 | Setting up an object just created: `genie.send()` after `instantiate()` | The message was lost without a warning: the object's scripts are created in the next frame | Step 8 | Approved, done: the message waits until the scripts have started |
| 15 | The end of *Hover* when a button is hidden | It kept the state, and its script heard nothing | Step 8, the hand cursor | Approved, done: it goes back to `Normal`, with the event |
| 16 | Starting music | Opening the file counted for the script's 20 ms. On a busy computer the script was stopped, and all sounds with it | Step 9. 4 ms normally | Approved, done for `play_music()` and `crossfade_to()` |

Found while preparing the phone version, and **fixed** in the engine:

| # | The game needs | What the engine did | Now |
|---|---|---|---|
| 17 | The whole picture in a phone's browser | The page was `100vh` high, which on phones counts the browser's address bar too: the bottom of the game was cut off | `100dvh`, the visible height, in `app/wasm/shell.html` |

Found then too, **waiting for the user's decision**:

| # | The game needs | What the engine does | How it was found |
|---|---|---|---|
| 18 | A sharp picture on a phone | The game view is drawn in the page's units and enlarged, not in the pixels of the screen (2 to 3 times as many) | The same screenshot; `resolve_viewport_size()` in `src/imgui/genie_ui_renderer.cpp`, from reading the code |
| 19 | A button that looks normal after a tap | It keeps its *Hover* look, because the pointer stays where the finger was | `route_ui_input()` in `src/imgui/viewport_input.cpp`, on touch screens |
| 20 | `canvas.match = 1.0` in a script | A syntax error: `match` is a keyword. `setattr()` works | `phone.py` |
| 22 | Balls with their number from the first picture on | A new object is drawn one frame before its scripts' `on_start` and the messages sent to it: all balls of the menu are a black 8 for that frame | Pictures of the first seconds, after gap 21 was closed. `tick()` in `src/scripting/script_runtime.cpp` starts new scripts only in the next frame |

Seen by the user in the finished game, and closed in the engine:

| # | The game needs | What the engine did | Now |
|---|---|---|---|
| 21 | Balls in the menu from the first picture on | `main_menu.py` makes them in `on_start`, while their shader and pictures were still loading: for a moment each was a gray square, and the cloth and the buttons came later | The menu [starts once everything is loaded](../../../docs/loading.md#when-a-scene-starts), also the prefabs its script names; a sprite never shows without its shader |

## Ideas for the tutorial

- Let the reader set the physics rate to 60 and play: the preview lies, and a hard break
  shoots through the rack.
- A ball with a world map as its picture shows at once how the shader's `uv` works.
