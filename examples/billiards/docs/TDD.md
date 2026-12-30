# Billiards — Technical Design Document

How [GDD.md](GDD.md) is built with the editor and scripts alone. Status: **waiting
for approval**. Section 8 lists what the engine lacks: **steps 3 and later need the
user's decision on it**.

## 1. Overview

- **The physics decides what happens, the rules decide what it means.** genie's
  rigid bodies move the balls. While they move, `Match` only writes down what
  happened: the *shot record*. When all rest, `rules.py`, a plain Python module
  that knows nothing about the scene, turns the record and the state of the game
  into the next state.
- **A ball is one square sprite and a shader.** A script keeps the orientation of
  the ball, and the shader works out for each pixel which point of the sphere shows
  there. No frames are drawn in advance, so every rotation is exact.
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
- `"input_maps": ["input/billiards.inputmap"]`, `"folders": ["../shared"]`, one
  startup package.

## 3. Scenes and layers

| Scene | Purpose | Layers, back to front |
|---|---|---|
| `menu.scene` | Main menu, settings, credits | Table (cloth), Balls (large rolling ones), UI (screen space) |
| `game.scene` | Table, in-game UI, result | Table, Shadows, Preview, Balls, Rail, Cue, UI (screen space) |

All sort by `Index`. The frame of the table is on *Rail*, over the balls, so that a
ball falling into a pocket goes under its edge. Every scene has a light: one
`Directional` light from the upper left, which the balls' normals answer to.

## 4. Objects and prefabs

| Object / prefab | Components | Scripts | Tags |
|---|---|---|---|
| `ball.prefab` | Pose; Sprite with `shaders/ball.shader`; Rigidbody (`Dynamic`, `Circle`, radius 2, friction 0, restitution 0.95, *Gravity Scale* 0, *Fixed Rotation*); Audio Source | `Ball`, `BallSkin` | `ball` |
| `big_ball.prefab` | Pose, Sprite with the same shader, no body | `BallSkin` | |
| Shadow of each ball | Sprite on *Shadows*, a soft disc, down and right of the ball | `Shadow` | |
| 6 cushions | Rigidbody (`Static`, `Box`, friction 0, restitution 0.75) | | `cushion` |
| 12 pocket jaws | The same, narrow boxes turned 45 degrees (corners) and 70 degrees (sides) | | `cushion` |
| 6 pockets | Trigger (`Circle`, radius 2), Sprite of the called mark | `Pocket` | `pocket` |
| Match | | `Match`, `ShotRecorder` | |
| Aim | | `Aim`, `Placement` | |
| Preview | Sprites: two dashed lines, two short lines, ghost ball | `Preview` | |
| Cue | Pose, Sprite, pivot at the tip | `Cue` | |
| `button.prefab`, `settings_panel.prefab` | UI rect, button, sprite, text; UI panel | `Button`, `SettingsPanel` | |
| Trays, Status, Strength, Message, Menu, Result | UI panels | one script each | |

- A trigger notices a ball when their edges touch. With a trigger of radius 2 and a
  ball of radius 2 that is when the centres are 4 apart, the pocket's radius.
- The pockets' middles lie outside the playing area: 3 units behind the cushion line at
  the sides, 1 unit in both directions at the corners. On the line itself, a side
  pocket would swallow every ball that rolls along the cushion.
- Friction is 0 between balls and with cushions, because the preview's formulas
  (section 5) hold only then. The rolling is shown, not simulated.
- A pocketed ball's object is destroyed after its fall. The cue ball in hand is a
  sprite without a body; putting it down creates a `ball.prefab`.

## 5. Scripts

| Script | Class | Responsibility | Talks to |
|---|---|---|---|
| `rules.py` | no behaviour | `Game` (players, groups, phase), `Shot` (the record), `judge(game, shot)` returns the outcome. No genie imports | |
| `table.py` | no behaviour | Sizes and spots; the game as every script reads it | |
| `match.py` | `Match` | Rack, turns, asks the rules, starts and ends games. The only one that changes the state | publishes |
| `shot_recorder.py` | `ShotRecorder` | Fills the record: first ball hit, balls that touched a cushion after it, balls pocketed and where. Says when all rest | `Match` |
| `ball.py` | `Ball` | One ball: slowing down, reports its collisions, falls into a pocket, its sounds | `ShotRecorder` |
| `ball_skin.py` | `BallSkin` | The orientation, from how far the object moved, and the shader's parameters | |
| `pocket.py` | `Pocket` | `on_enter` of a ball; the called mark | `ShotRecorder` |
| `aim.py` | `Aim` | The mouse: aim, pull, cancel, shoot, call a pocket | `Match`, `Cue`, `Preview` |
| `placement.py` | `Placement` | Ball in hand: where it may stand | `Match` |
| `preview.py` | `Preview` | Works out and shows the lines | |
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

### The turning ball

The orientation is a quaternion `q`, starting at random when racked. A ball of
radius `r` that moved by `(dx, dy)` has turned by `distance / r` around the axis
`(-dy, dx, 0)`, which lies on the table at a right angle to the way:

```python
def on_late_tick(self, dt):                   # after physics
    here = self.object.pose.position.xy
    d = here - self.last
    self.last = here
    length = d.length()
    if length > 0:
        half = length / self.radius / 2
        s = math.sin(half) / length
        self.q = normalized(multiply((-d.y * s, d.x * s, 0, math.cos(half)), self.q))
        self.object.sprite.shader_params.orientation = self.q
```

The shader (`shaders/ball.frag.glsl`) does the reverse for each pixel:

1. The pixel's place in the sprite, `p.xy` from -1 to 1. Outside the circle it is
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

### Slowing down

Rolling takes the same speed away each second, while a body's *Linear Damping* takes
a share of it. See gap 5: with a setting for it, `Ball` needs no code.

### The preview

`u` is the direction of the shot, `r` the radius.

1. Cast a circle of radius `r` from the cue ball along `u` (gap 3). It gives the
   ghost ball `g` and what it touches.
2. **A ball at `b`:** `n = (b - g) / 2r`. It leaves along `n` with the share
   `0.975 * dot(u, n)` of the speed (half of 1 + 0.95). The cue ball keeps
   `u - 0.975 * dot(u, n) * n`. Direction and length of the two short lines.
3. **A cushion with normal `n`:** the speed along `n` turns around and keeps 75 %, so
   the angle is a little flatter than a mirror's. Cast once more from there.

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
- A press over the interface (`genie.ui.is_pointer_over_ui()`) does not begin a pull.
- Release calls `rigidbody.set_linear_velocity()` when the cue's tip arrives, two or
  three frames later.

## 6. Input

`input/billiards.json`, one map *Table*:

| Action | Kind | Binding | Channel |
|---|---|---|---|
| `shoot` | button | mouse left | `table_shoot` |
| `cancel` | button | mouse right | `table_cancel` |

Buttons and sliders use the engine's own UI input.

## 7. Collision, UI, animation, audio, saving

- **Collision:** `on_collide(other)` of a ball tells the recorder, which reads the
  tags. The order of the calls is the order of the collisions; the first with the cue
  ball is the *first ball hit*. Check this early.
- **Rest:** all speeds are 0 and no ball is falling, for 10 frames.
- **Racking:** the balls stand 0.02 units apart, so that they do not push each other.
- **Animation:** `result.animation` moves the panel, the title and the trophy. The 8
  ball of the result is a `big_ball.prefab` and turns because it moves. Confetti is a
  particle burst.
- **Audio:** each ball has its own Audio Source, so several clicks can sound at once.
  Volume follows the speed of the hit (gap 6).
- **Saving:** only `genie.settings`: volumes, fullscreen, `billiards.cloth`,
  `billiards.preview`.

## 8. Risks and engine gaps

### Gaps found while designing: the user decides

Following [examples/CLAUDE.md](../../CLAUDE.md), nothing here works around them. How
each was found, with the measurements, is in [NOTES](NOTES.md).

| # | The game needs | The engine | Suggestion | Needed for |
|---|---|---|---|---|
| 1 | Fast balls that hit exactly | Physics runs at a fixed 60 steps a second. In Box2D alone, at that rate a cut shot at medium speed leaves up to 34 degrees off, and at the speed of a break balls pass through each other | A project setting `physics.step_rate` (default 60), and with it the limit of 5 steps a frame. This game would use 1920 | Step 3: **the game cannot be made without it** |
| 2 | Balls that keep 95 % of the speed, cushions 75 % | A contact uses the **larger** *Restitution* of the two, so cushions would keep 95 % too | A field for how the two are combined, like Unity's *Bounce Combine* (`Maximum`, `Minimum`, `Multiply`, `Average`) | Step 3 |
| 3 | The path of a ball, which is as wide as a ball | `genie.physics.ray_cast` only: a line without width | `genie.physics.circle_cast(scene, from, to, radius)` with the same result, plus the circle's centre | Step 5 |
| 4 | The place of a pixel within its sprite | `v_uv` is the place in the atlas page, and the shader does not know the image's rectangle | A varying `v_local`, 0 to 1 over the sprite, in the sprite shader prelude | Step 2 |
| 5 | Balls that lose a constant speed each second | Only *Linear Damping*, a share of the speed: balls creep for a long time | A field *Linear Friction* (units a second, each second) | Step 3 |
| 6 | Louder clicks for harder hits | `on_collide(other)` does not say how hard | The speed of the impact, which Box2D reports, in the `collision_begin` event and as something scripts can read | Step 9 |
| 7 | A ball put somewhere else | Setting the position of a `Dynamic` body has no effect: the physics writes its own back | A method `teleport(x, y)` on the Rigidbody. Without it: destroy the ball and create another, which this design does because the ball is gone anyway | Not needed |

### Risks

| Risk | Check |
|---|---|
| 1920 steps a second cost too much, with the engine's own work and events around each | Box2D alone takes about 0.15 ms a frame. Measure in the engine, first thing in step 3; if it is too much, more steps only while something moves fast |
| A list written to `shader_params` each frame from a script | Step 2: the script bridge accepts lists; no example does it yet |
| The ball's picture shimmers at 28 pixels | Step 2: four samples, and pictures of 256 x 128 |
| Order of `on_collide` and `on_enter` within one frame | A test with two collisions in one frame |
| Aiming is too coarse with the cursor near the cue ball | Play it; if so, turning slows down near the ball |
| No room to pull when the cue ball is at the edge of the window | Play it: the pull starts at the cursor, not at the ball |
| Feel: speed, slowing down, cushions | The user judges |

## 9. Build order

| # | Step | Result to check | Status |
|---|---|---|---|
| 1 | Project; the decisions of section 8, approved ones added to the engine | Gaps 1, 2 and 4 closed, with tests | |
| 2 | The ball shader | A ball moved by hand turns correctly in every direction | |
| 3 | Table and physics | A break: nothing passes through, all come to rest, speeds feel right | |
| 4 | Aim, pull, shoot | The cue ball can be shot around the table | |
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
- **Rolling:** the quaternion functions, in the same way: a quarter turn in four
  directions, one circumference, 10,000 small steps without drifting.
- **Preview against physics:** shots at 3 cut angles and 4 strengths in the real scene;
  the ball hit must leave within 1 degree of the line, 2 at full strength.
- **Break:** 20 breaks at full strength; every ball is on the table or in a pocket.
- **Whole games:** `tests/play.py` plays with real clicks through the MCP server: a
  shot with its pull, a cancelled one, a scratch, and a rack set up so that one
  shot wins. In `ctest` as `example_billiards_*`.
- **By eye:** screenshots of a ball in eight directions on both renderers.
- **By hand:** feel, sound and pace, by the user.
