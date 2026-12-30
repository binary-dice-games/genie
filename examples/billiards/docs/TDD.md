# Billiards — Technical Design Document

How [GDD.md](GDD.md) is built with the editor and scripts alone. Status:
**approved**. The engine changes it needs are made (section 8).

## 1. Overview

- **The physics decides what happens, the rules decide what it means.** genie's
  rigid bodies move the balls. While they move, `Match` only writes down what
  happened: the *shot record*. When all rest, `rules.py`, a plain Python module
  that knows nothing about the scene, turns the record and the state of the game
  into the next state.
- **A ball is one square sprite and a shader.** A script keeps the orientation of
  the ball, and the shader works out for each pixel which point of the sphere shows
  there. No frames are drawn in advance, so every rotation is exact.
- **Box2D moves and collides, a script spins.** Box2D knows only turning around the
  vertical axis. `cloth.py`, a plain module, holds the rest: what the cue gives a ball, how
  the cloth changes speed and spin, how side spin leaves a cushion. The balls and the
  preview use the same functions.
- **One table, one description.** Cushions and pockets are objects of the scene; the
  preview asks the physics world, so it cannot disagree with it.

Engine guides: [scripting](../../../docs/scripting.md),
[sprite shaders](../../../docs/examples.md#authoring-a-sprite-shader),
[game UI](../../../docs/game_ui.md), [animation](../../../docs/animation.md),
[physics design](../../../spec/11_physics/DESIGN.md).

## 2. Project settings

- 1280 x 720. The art is smooth, not pixel art: atlases use the *linear* filter.
- **World units: a ball is 4 units wide.** Box2D is made for speeds below 400 units
  a second, which it also enforces, and for contacts thicker than its tolerance of
  0.02 units. With 4 units the fastest shot is 360 units a second, and the tolerance
  is half a percent of a ball.

| Size | Balls | Units | Pixels |
|---|---|---|---|
| Ball | 1 | 4 | 28 |
| Playing area | 36 x 18 | 144 x 72 | 1008 x 504 |
| With frame | 40 x 22 | 160 x 88 | 1120 x 616 |
| Pocket radius (where the centre falls) | 1 | 4 | 28 |

- Camera: *Orthographic Size* 51.43 (7 pixels a unit), moved up by 7 units: the
  table stands at the bottom, and 90 pixels remain on top for the interface.
- Physics plane: the floor. The world's gravity points down the screen, so every ball
  has *Gravity Scale* 0.
- `"physics": {"step_rate": 1920}` in `"settings"`: a ball then moves at most 5 % of its
  width in a step, which the preview's promise needs ([NOTES](NOTES.md)).
- `"input_maps": ["input/billiards.inputmap"]`, `"folders": ["../shared"]`, one
  startup package.

## 3. Scenes and layers

| Scene | Purpose | Layers, back to front |
|---|---|---|
| `menu.scene` | Main menu, settings, credits | Table (cloth), Balls (large rolling ones), UI (screen space) |
| `game.scene` | Table, in-game UI, result | Table, Shadows, Preview, Balls, Rail, Cue, Tools (spot and angle of the cue), UI (screen space) |

All sort by `Index`. The frame of the table is on *Rail*, over the balls, so that a
ball falling into a pocket goes under its edge. Every scene has a light: one
`Directional` light from the upper left, which the balls' normals answer to.

## 4. Objects and prefabs

| Object / prefab | Components | Scripts | Tags |
|---|---|---|---|
| `ball.prefab` | Pose; Sprite with `shaders/ball.shader`; Rigidbody (`Dynamic`, `Circle`, radius 2, friction 0, restitution 0.95, *Restitution Combine* `Minimum`, *Gravity Scale* 0, *Linear Friction* 32, *Fixed Rotation*); Audio Source | `Ball`, `BallSkin` | `ball` |
| `big_ball.prefab` | Pose, Sprite with the same shader, no body | `BallSkin` | |
| Shadow of each ball | Sprite on *Shadows*, a soft disc, down and right of the ball | `Shadow` | |
| 6 cushions | Rigidbody (`Static`, `Box`, friction 0, restitution 0.75) | | `cushion` |
| 12 pocket jaws | The same, narrow boxes turned 45 degrees (corners) and 70 degrees (sides) | | `cushion` |
| 6 pockets | Trigger (`Circle`, radius 2), Sprite of the called mark | `Pocket` | `pocket` |
| Match | | `Match`, `ShotRecorder` | |
| Aim | | `Aim`, `Placement` | |
| Preview | Sprites: two dashed lines, two short lines, ghost ball | `Preview` | |
| Cue | Pose, Sprite, pivot at the tip | `Cue` | |
| Spot, Angle | A `big_ball.prefab` with a red dot; an arc with a handle | `Spot`, `Angle` | |
| `button.prefab`, `settings_panel.prefab` | UI rect, button, sprite, text; UI panel | `Button`, `SettingsPanel` | |
| Trays, Status, Strength, Message, Menu, Result | UI panels | one script each | |

- A trigger notices a ball when their edges touch. With a trigger of radius 2 and a
  ball of radius 2 that is when the centres are 4 apart, the pocket's radius.
- The pockets' middles lie outside the playing area: 3 units behind the cushion line at
  the sides, 1 unit in both directions at the corners. On the line itself, a side
  pocket would swallow every ball that rolls along the cushion.
- Friction is 0 between balls and with cushions, because the preview's formulas
  (section 5) hold only then. The cloth and the side spin at a cushion are ours.
- A pocketed ball's object is destroyed after its fall, except the cue ball: it is hidden
  and comes back with `rigidbody.teleport()`.
- *Spot* and *Angle* are objects of the world, not of the interface: the camera does not
  move, and `genie.camera.pointer_world()` then serves for dragging them.

## 5. Scripts

| Script | Class | Responsibility | Talks to |
|---|---|---|---|
| `rules.py` | no behaviour | `Game` (players, groups, phase), `Shot` (the record), `judge(game, shot)` returns the outcome. No genie imports | |
| `cloth.py` | no behaviour | `strike`, `step`, `cushion`: speed and spin (below). No genie imports | |
| `table.py` | no behaviour | Sizes and spots; the game as every script reads it | |
| `match.py` | `Match` | Rack, turns, asks the rules, starts and ends games. The only one that changes the state | publishes |
| `shot_recorder.py` | `ShotRecorder` | Fills the record: first ball hit, balls that touched a cushion after it, balls pocketed and where. Says when all rest | `Match` |
| `ball.py` | `Ball` | One ball: its spin, which `cloth.py` changes; reports its collisions, falls into a pocket, its sounds | `ShotRecorder` |
| `ball_skin.py` | `BallSkin` | The orientation, from the spin, and the shader's parameters | `Ball` |
| `pocket.py` | `Pocket` | `on_enter` of a ball; the called mark | `ShotRecorder` |
| `aim.py` | `Aim` | The mouse: aim, pull, cancel, shoot, call a pocket | `Match`, `Cue`, `Preview` |
| `placement.py` | `Placement` | Ball in hand: where it may stand | `Match` |
| `preview.py` | `Preview` | Works out and shows the lines | |
| `spot.py`, `angle.py` | `Spot`, `Angle` | Where the cue hits, how high it is held | `Aim` |
| `cue.py`, `shadow.py` | | Follow the aim; follow a ball | |
| `trays.py`, `status.py`, `strength.py`, `message.py`, `result.py`, `game_menu.py` | | One part of the screen each | subscribe |
| `main_menu.py`, `settings_panel.py`, `button.py`, `sound.py` | | As in the chess example | |

`Match` publishes `rack_set`, `turn_changed`, `shot_played`, `ball_pocketed`,
`foul`, `groups_decided` and `game_over` with `genie.publish`; the others subscribe
and never change the state.

### States

```
Placing --> Aiming --> Pulling --> Moving --> judged --> Aiming | Placing | Over
              ^           |
              +- cancel --+
```

*Placing* comes first at the break and with ball in hand. *Aiming* with only the 8
left needs a called pocket before *Pulling*. The game menu sets `genie.time.scale`
to 0.

### Spin

Coordinates: x right, y down the screen, z towards the viewer, with the usual formulas for
cross products. `v` is the ball's speed on the table (Box2D's), `w` its spin, a `vec3` in
radians a second (ours), `r` the radius.

**The hit** (`strike`): the cue moves along `f = (d cos t, -sin t)`, where `d` is the aim and
`t` the angle of the cue, and hits `a` radii to the right and `b` above the middle.

```
v = speed * cos t * d
w = 2.5 * speed / r * (a * cross(right, f) + b * cross(up, f))
```

With `t` = 0, `b` = 0.4 is the hit after which a ball rolls at once. The swerve needs no
rule of its own: a raised cue tilts the axis of the side spin forwards.

**The cloth** (`step`, once a frame in `on_tick`): the ball's lowest point moves over the
cloth with the *slip* `u = (v.x - r * w.y, v.y + r * w.x)`.

- Sliding (`u` is not 0): the cloth pushes against the slip with 160 units a second, each
  second: `v` changes by that, and `w` with it. The slip shrinks 3.5 times as fast.
- When the slip would be used up in this frame, the ball rolls: `v -= u * 2/7`, and `w`
  follows from `v`: `(-v.y, v.x) / r`.
- *Linear Friction* of the body slows the ball in both cases. `w.z` loses 40 a second, each
  second.

A ball that only rolls needs nothing done: `w` follows from `v`. **After a hit between balls
nothing needs to be done either:** Box2D changes `v`, `w` stays, and so the cue ball slides
again, forwards or backwards. That is follow and draw.

**A cushion** (`cushion`, in `on_contact`, whose `normal` is that of the cushion): the ball's
side rubs on it. Along the cushion the speed changes by up to 2/7 of the slip there, but by no
more than 0.2 times the change across it, and `w.z` changes with it. The new speed counts from
the next physics step.

### The turning ball

The orientation is a quaternion `q`, starting at random when racked. In a time `dt` the ball
turns by `length(w) * dt` around `w`:

```python
def on_late_tick(self, dt):                   # after physics
    w = self.ball.spin
    speed = w.length()
    if speed > 0:
        half = speed * dt / 2
        s = math.sin(half) / speed
        self.q = normalized(multiply((w.x * s, w.y * s, w.z * s, math.cos(half)), self.q))
        self.object.sprite.shader_params.orientation = self.q
```

The shader (`shaders/ball.frag.glsl`) does the reverse for each pixel:

1. The pixel's place in the sprite, `p.xy` from -1 to 1, from `v_uv` and a parameter with the
   usage `ImageRect`. Outside the circle it is
   empty; the edge is softened over one pixel.
2. The point of the sphere there: `p = (x, y, sqrt(1 - x*x - y*y))`, z towards the
   viewer.
3. Turned back by the orientation, `s = conjugate(q) * p`: the same point on the
   ball at rest.
4. Longitude and latitude of `s` are the place in the ball's picture:
   `uv = (atan(s.x, s.z) / 2pi + 0.5, asin(s.y) / pi + 0.5)`. It reads the picture
   at four points around it, since textures have no smaller versions.
5. `genie_finish(color, normal, emissive)` with the normal `p.xy * 0.5 + 0.5`, so the
   engine's light shades the sphere. The highlight does not turn with the ball: it
   is white, with `emissive` 1.

| Shader input | Kind | Set by |
|---|---|---|
| `orientation` | 4 numbers, `Custom` | `BallSkin`, each frame the ball moves |
| `gloss` | 1 number, `Custom` | the prefab |
| `ball_map` | texture, the ball's picture (2:1) | `BallSkin`, from the ball's number |

The maths of steps 2 to 4 and of the script was checked outside the engine: marks
move with the ball in every direction, and one circumference is one full turn
([NOTES](NOTES.md)).

### The preview

`u` is the direction of the shot, `r` the radius.

1. `genie.physics.circle_cast` moves a circle of radius `r` from the cue ball along `u`. It
   gives the ghost ball `g` and what it touches. With side spin and a raised cue the way is
   curved: `cloth.step` gives its points, and a circle is cast along each piece, at most 40.
2. **A ball at `b`:** `n = (b - g) / 2r`. It leaves along `n` with the share
   `0.975 * dot(u, n)` of the speed (half of 1 + 0.95). The cue ball keeps
   `u - 0.975 * dot(u, n) * n` and its spin: `cloth.step` draws the way it takes from there,
   for half a second.
3. **A cushion with normal `n`:** the speed along `n` turns around and keeps 75 %, so
   the angle is a little flatter than a mirror's; `cloth.cushion` adds the side spin. Cast
   once more from there.

These are the formulas of the solver without friction, for one ball touched at a
time. A ball that touches a second one from the start, as in the rack, behaves
differently, and the preview does not claim to know.

### Aiming and strength

- `genie.camera.pointer_world()` gives the point under the mouse. The direction is
  from the cue ball to it.
- On press, `Aim` stores the direction and the point. The pull is
  `dot(start - now, direction)`, 0 to 180 pixels (25.7 units), and the speed
  is `90 * pull ** 1.5` ball widths a second for a pull from 0 to 1: finer
  control at the soft end.
- A press over the interface (`genie.ui.is_pointer_over_ui()`), *Spot* or *Angle* does not
  begin a pull.
- When the cue's tip arrives, two or three frames after the release, `cloth.strike` gives
  the ball's spin and the speed for `rigidbody.set_linear_velocity()`.

## 6. Input

`input/billiards.json`, one map *Table*:

| Action | Kind | Binding | Channel |
|---|---|---|---|
| `shoot` | button | mouse left | `table_shoot` |
| `cancel` | button | mouse right | `table_cancel` |

Buttons and sliders use the engine's own UI input.

## 7. Collision, UI, animation, audio, saving

- **Collision:** `on_contact(contact)` of a ball tells the recorder, which reads the
  tags. The order of the calls is the order of the collisions; the first with the cue
  ball is the *first ball hit*. Check this early.
- **Rest:** all speeds are 0 and no ball is falling, for 10 frames.
- **Racking:** the balls stand 0.02 units apart, so that they do not push each other.
- **Animation:** `result.animation` moves the panel, the title and the trophy. The 8
  ball of the result is a `big_ball.prefab` and turns because it moves. Confetti is a
  particle burst.
- **Audio:** each ball has its own Audio Source, so several clicks can sound at once.
  Volume follows `contact['speed']`.
- **Saving:** only `genie.settings`: volumes, fullscreen, `billiards.cloth`,
  `billiards.preview`.

## 8. Risks and engine gaps

### Gaps found while designing: closed in the engine

All approved by the user. How each was found is in [NOTES](NOTES.md).

| # | The game needed | The engine now has |
|---|---|---|
| 1 | Fast balls that hit exactly | `"physics.step_rate"` in the project's settings |
| 2 | Balls that keep 95 % of the speed, cushions 75 % | *Restitution Combine* on the Rigidbody |
| 3 | The path of a ball, which is as wide as a ball | `genie.physics.circle_cast()` |
| 4 | The place of a pixel within its sprite | The shader parameter usage `ImageRect` |
| 5 | Balls that lose a constant speed each second | *Linear Friction* on the Rigidbody |
| 6 | Louder clicks for harder hits, and a cushion's direction | The callback `on_contact(contact)` with speed, point and normal |
| 7 | A ball put somewhere else | `rigidbody.teleport(x, y)` |

See [Rigid bodies from scripts](../../../docs/scripting.md#rigid-bodies-from-scripts).

### Risks

| Risk | Check |
|---|---|
| 1920 steps a second cost too much, with the engine's own work around each | Measured in the engine (`tests/bench/bench_physics.cpp`): 0.46 ms a frame with 16 moving balls, 0.03 at 60 steps. Affordable; the scripts' work for each collision is still to be measured in step 3 |
| A list written to `shader_params` each frame from a script | Step 2: the script bridge accepts lists; no example does it yet |
| The ball's picture shimmers at 28 pixels | Step 2: four samples, and pictures of 256 x 128 |
| Order of `on_collide` and `on_enter` within one frame | A test with two collisions in one frame |
| Aiming is too coarse with the cursor near the cue ball | Play it; if so, turning slows down near the ball |
| No room to pull when the cue ball is at the edge of the window | Play it: the pull starts at the cursor, not at the ball |
| Many casts and small steps for a curved preview, each frame | Step 5: measure; only when the aim changed, fewer pieces if needed |
| Cloth steps once a frame, so a curve depends a little on the frame rate | Computed: the end of a strong curve moves by 0.3 ball widths between 30 and 1920 a second, 0.1 between 60 and 144 |
| Feel: speed, slowing down, spin, cushions | The user judges |

## 9. Build order

| # | Step | Result to check | Status |
|---|---|---|---|
| 0 | The engine changes of section 8 | Each has tests that pass | done |
| 1 | Project | It opens, with placeholder art | |
| 2 | The ball shader | A ball moved by hand turns correctly in every direction | |
| 3 | Table and physics | A break: nothing passes through, all come to rest, speeds feel right | |
| 4 | Aim, pull, shoot; the spin | The cue ball can be shot around the table; draw, follow, side, swerve | |
| 5 | The preview | It agrees with the shot as closely as the GDD asks | |
| 6 | The rules, without a scene | Tests for every row of the GDD's section 4 | |
| 7 | Rules and table together: turns, fouls, ball in hand, called pocket | A whole game to the 8 ball | |
| 8 | Interface, main menu, settings | Everything can be reached with the mouse; choices are kept | |
| 9 | Sound and music | Every event is heard | |
| 10 | Result window and its animation | Win and loss, each with its reason | |
| 11 | The real art | As the art guide shows | |
| 12 | Polish, packaged build | The GDD's checklist | |

Steps 1 to 10 use placeholder art ([ART_GUIDE](ART_GUIDE.md)).

## 10. Testing

- **Rules:** `tests/test_rules.py` gives `judge()` a state and a record for every
  foul, break rule and result; it runs in the engine's interpreter
  (`tests/test_example_billiards.cpp`, as for chess).
- **Rolling and spin:** the quaternion functions and `cloth.py`, in the same way: a quarter
  turn in four directions, one circumference, 10,000 small steps without drifting; draw comes
  back, follow runs on, a hit at 0.4 rolls at once, swerve and cushion go to the right side.
- **Preview against physics:** shots at 3 cut angles and 4 strengths in the real scene;
  the ball hit must leave within 1 degree of the line, 2 at full strength.
- **Break:** 20 breaks at full strength; every ball is on the table or in a pocket.
- **Whole games:** `tests/play.py` plays with real clicks through the MCP server: a
  shot with its pull, a cancelled one, a scratch, and a rack set up so that one
  shot wins. In `ctest` as `example_billiards_*`.
- **By eye:** screenshots of a ball in eight directions on both renderers.
- **By hand:** feel, sound and pace, by the user.
