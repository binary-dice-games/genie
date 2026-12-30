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

## Engine gaps

What the engine lacks or gets wrong, found while designing. Not worked around: the user
decides (see [examples/CLAUDE.md](../../CLAUDE.md)). The numbers are those of the TDD's
section 8, which also has the suggestions.

| # | The game needs | What the engine does | How it was found | User's decision |
|---|---|---|---|---|
| 1 | Exact, fast collisions | Fixed 60 physics steps a second, at most 5 a frame | Measured above; `kFixedTimeStep`, `kMaxStepsPerTick` in `src/physics/physics_manager.cpp` | |
| 2 | Cushions softer than balls | The larger *Restitution* counts | Measured above | |
| 3 | A cast as wide as a ball | Ray casts only | `src/physics`, spec/11 "Ray casting" | |
| 4 | A pixel's place within its sprite, for the shader | `v_uv` is the place in the atlas page | `docs/examples.md`, `src/render/sprite_shader_prelude.cpp` | |
| 5 | A constant loss of speed | *Linear Damping* only | `RigidbodyComponent`'s fields | |
| 6 | How hard a collision was | The event has only the other object | `publish_contact_events()` | |
| 7 | Moving a `Dynamic` body by script | Its position is overwritten | `sync_pre_step()`, `write_back()` | |

## Ideas for the tutorial

- Let the reader set the physics rate to 60 and play: the preview lies, and a hard break
  shoots through the rack.
- A ball with a world map as its picture shows at once how the shader's `uv` works.
